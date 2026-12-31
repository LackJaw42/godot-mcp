#pragma once
#include "json.h"
#include "sha256.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace mcp {

inline std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
}

inline std::string path_to_utf8(const std::filesystem::path &p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

inline std::string to_slash(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

#ifdef _WIN32
inline std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty())
        return {};
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                  static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0)
        throw std::runtime_error("invalid UTF-8 string");
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()),
                        out.data(), len);
    return out;
}

inline std::wstring quote_win_arg(const std::wstring &arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            backslashes++;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(c);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

inline std::wstring build_win_cmdline(const std::string &exe,
                                      const std::vector<std::string> &args) {
    std::wstring cmd = quote_win_arg(utf8_to_wide(exe));
    for (const auto &a : args) {
        cmd.push_back(L' ');
        cmd += quote_win_arg(utf8_to_wide(a));
    }
    return cmd;
}
#endif

struct PathInfo {
    bool exists = false;
    bool is_symlink = false;
    bool is_regular = false;
    bool is_dir = false;
    uint64_t size = 0;
};

inline PathInfo lstat_path(const std::filesystem::path &p) {
    PathInfo info;
    std::error_code ec;
    auto st = std::filesystem::symlink_status(p, ec);
    if (ec || st.type() == std::filesystem::file_type::not_found)
        return info;
    info.exists = true;
    info.is_symlink = (st.type() == std::filesystem::file_type::symlink);
    info.is_regular = (st.type() == std::filesystem::file_type::regular);
    info.is_dir = (st.type() == std::filesystem::file_type::directory);
    if (info.is_regular) {
        auto sz = std::filesystem::file_size(p, ec);
        if (!ec)
            info.size = sz;
    }
    return info;
}

inline std::string read_file_bytes(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot open file: " + path_to_utf8(p));
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad())
        throw std::runtime_error("failed reading file: " + path_to_utf8(p));
    return data;
}

inline void mkdir_all_mode(const std::filesystem::path &dir, bool private_dir) {
    if (dir.empty())
        return;
    std::error_code ec;
    bool existed = std::filesystem::exists(dir, ec);
    std::filesystem::create_directories(dir, ec);
    if (ec)
        throw std::runtime_error("cannot create directory: " + ec.message());
#ifndef _WIN32
    if (!existed && private_dir)
        chmod(dir.c_str(), 0700);
#else
    (void)existed;
    (void)private_dir;
#endif
}

inline void atomic_write_file(const std::filesystem::path &path, std::string_view data) {
    auto dir = path.parent_path();
    if (dir.empty())
        dir = ".";
    auto tmp = dir / utf8_path(".mcp-" + random_hex(8));
    auto cleanup = [&]() {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
    };
#ifdef _WIN32
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("cannot create temporary file");
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) {
        cleanup();
        throw std::runtime_error("failed writing temporary file");
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        auto err = GetLastError();
        cleanup();
        throw std::runtime_error("cannot replace file (Windows error " + std::to_string(err) + ")");
    }
#else
    mode_t mode = 0600;
    struct stat st {};
    if (stat(path.c_str(), &st) == 0)
        mode = st.st_mode & 0777;
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0)
        throw std::runtime_error(std::string("cannot create temporary file: ") + strerror(errno));
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            int e = errno;
            close(fd);
            cleanup();
            throw std::runtime_error(std::string("write failed: ") + strerror(e));
        }
        off += static_cast<size_t>(n);
    }
    if (close(fd) != 0) {
        int e = errno;
        cleanup();
        throw std::runtime_error(std::string("close failed: ") + strerror(e));
    }
    chmod(tmp.c_str(), mode);
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        int e = errno;
        cleanup();
        throw std::runtime_error(std::string("rename failed: ") + strerror(e));
    }
#endif
}

inline void write_file_exclusive(const std::filesystem::path &path, std::string_view data) {
#ifdef _WIN32
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw std::runtime_error("file already exists or unavailable");
    size_t off = 0;
    while (off < data.size()) {
        DWORD written = 0;
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - off, 1 << 20));
        if (!WriteFile(h, data.data() + off, chunk, &written, nullptr)) {
            CloseHandle(h);
            throw std::runtime_error("write failed");
        }
        off += written;
    }
    CloseHandle(h);
#else
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0)
        throw std::runtime_error("file already exists or unavailable");
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            throw std::runtime_error("write failed");
        }
        off += static_cast<size_t>(n);
    }
    if (close(fd) != 0)
        throw std::runtime_error("close failed");
#endif
}

// --- Cross-platform loopback TCP sockets ---

#ifdef _WIN32
using NativeSocket = SOCKET;
static constexpr NativeSocket kInvalidSocket = INVALID_SOCKET;
inline void init_sockets() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
}
inline void close_native_socket(NativeSocket s) {
    if (s != kInvalidSocket)
        closesocket(s);
}
#else
using NativeSocket = int;
static constexpr NativeSocket kInvalidSocket = -1;
inline void init_sockets() {}
inline void close_native_socket(NativeSocket s) {
    if (s >= 0)
        ::close(s);
}
#endif

class SocketConn {
    NativeSocket sock_ = kInvalidSocket;

  public:
    SocketConn() = default;
    explicit SocketConn(NativeSocket s) : sock_(s) {}
    SocketConn(const SocketConn &) = delete;
    SocketConn &operator=(const SocketConn &) = delete;
    SocketConn(SocketConn &&o) noexcept : sock_(o.sock_) { o.sock_ = kInvalidSocket; }
    SocketConn &operator=(SocketConn &&o) noexcept {
        if (this != &o) {
            close();
            sock_ = o.sock_;
            o.sock_ = kInvalidSocket;
        }
        return *this;
    }
    ~SocketConn() { close(); }

    bool valid() const { return sock_ != kInvalidSocket; }
    void shutdown_io() {
        NativeSocket s = sock_;
        if (s != kInvalidSocket) {
#ifdef _WIN32
            shutdown(s, SD_BOTH);
#else
            shutdown(s, SHUT_RDWR);
#endif
        }
    }
    void close() {
        if (sock_ != kInvalidSocket) {
            close_native_socket(sock_);
            sock_ = kInvalidSocket;
        }
    }
    void set_timeout(int seconds) {
        if (sock_ == kInvalidSocket)
            return;
#ifdef _WIN32
        DWORD ms = static_cast<DWORD>(seconds * 1000);
        setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&ms), sizeof(ms));
        setsockopt(sock_, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&ms), sizeof(ms));
#else
        timeval tv{seconds, 0};
        setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(sock_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    }
    int read_some(char *buf, size_t len) {
        if (sock_ == kInvalidSocket)
            return -1;
#ifdef _WIN32
        int n = recv(sock_, buf, static_cast<int>(std::min<size_t>(len, 65536)), 0);
        return n;
#else
        for (;;) {
            ssize_t n = recv(sock_, buf, len, 0);
            if (n < 0 && errno == EINTR)
                continue;
            return static_cast<int>(n);
        }
#endif
    }
    bool write_all(std::string_view data) {
        size_t off = 0;
        while (off < data.size()) {
#ifdef _WIN32
            int chunk = static_cast<int>(std::min<size_t>(data.size() - off, 65536));
            int n = send(sock_, data.data() + off, chunk, 0);
            if (n <= 0)
                return false;
            off += static_cast<size_t>(n);
#else
            ssize_t n = send(sock_, data.data() + off, data.size() - off, MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                return false;
            }
            if (n == 0)
                return false;
            off += static_cast<size_t>(n);
#endif
        }
        return true;
    }
};

class TcpListener {
    NativeSocket sock_ = kInvalidSocket;
    uint16_t port_ = 0;
    std::atomic<bool> closed_{true};
#ifndef _WIN32
    int wake_[2] = {-1, -1};
#endif

  public:
    ~TcpListener() { close(); }

    uint16_t port() const { return port_; }

    uint16_t bind_loopback() {
        close();
        init_sockets();
#ifdef _WIN32
        sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock_ == kInvalidSocket)
            throw std::runtime_error("cannot create TCP socket");
        BOOL excl = TRUE;
        setsockopt(sock_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&excl),
                   sizeof(excl));
#else
        sock_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (sock_ < 0)
            throw std::runtime_error("cannot create TCP socket");
        if (pipe2(wake_, O_CLOEXEC | O_NONBLOCK) != 0) {
            close_native_socket(sock_);
            sock_ = kInvalidSocket;
            throw std::runtime_error("cannot create wake pipe");
        }
#endif
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (bind(sock_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
            close();
            throw std::runtime_error("cannot bind 127.0.0.1");
        }
        if (listen(sock_, 64) != 0) {
            close();
            throw std::runtime_error("cannot listen on 127.0.0.1");
        }
        socklen_t len = sizeof(addr);
        if (getsockname(sock_, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
            close();
            throw std::runtime_error("getsockname failed");
        }
        port_ = ntohs(addr.sin_port);
        closed_.store(false);
        return port_;
    }

    SocketConn accept_client() {
        if (closed_.load())
            return {};
#ifdef _WIN32
        NativeSocket c = accept(sock_, nullptr, nullptr);
        if (c == kInvalidSocket)
            return {};
        return SocketConn(c);
#else
        for (;;) {
            if (closed_.load())
                return {};
            pollfd fds[2] = {{sock_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
            int r = poll(fds, 2, -1);
            if (r < 0) {
                if (errno == EINTR)
                    continue;
                return {};
            }
            if (fds[1].revents & (POLLIN | POLLHUP | POLLERR))
                return {};
            if (fds[0].revents & POLLIN) {
                int c = accept4(sock_, nullptr, nullptr, SOCK_CLOEXEC);
                if (c >= 0)
                    return SocketConn(c);
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                    continue;
                return {};
            }
            if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
                return {};
        }
#endif
    }

    void close() {
        closed_.store(true);
#ifndef _WIN32
        if (wake_[1] >= 0) {
            char b = 1;
            if (write(wake_[1], &b, 1) < 0) {
            }
        }
#endif
        if (sock_ != kInvalidSocket) {
#ifdef _WIN32
            shutdown(sock_, SD_BOTH);
#else
            shutdown(sock_, SHUT_RDWR);
#endif
            close_native_socket(sock_);
            sock_ = kInvalidSocket;
        }
#ifndef _WIN32
        if (wake_[0] >= 0) {
            ::close(wake_[0]);
            wake_[0] = -1;
        }
        if (wake_[1] >= 0) {
            ::close(wake_[1]);
            wake_[1] = -1;
        }
#endif
        port_ = 0;
    }
};

// --- Ring buffer for game / CLI diagnostics ---

class LogBuffer {
    std::mutex mu_;
    std::deque<Json> entries_;
    std::string partial_;

    void push_line(std::string_view raw) {
        while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n'))
            raw.remove_suffix(1);
        size_t first = raw.find_first_not_of(" \t");
        if (first == std::string_view::npos)
            return;
        std::string s(raw);
        std::string level = "output";
        if (s.find("ERROR:") != std::string::npos)
            level = "error";
        else if (s.find("WARNING:") != std::string::npos)
            level = "warning";
        Json m = Json::object({{"type", level}, {"message", s.substr(0, std::min<size_t>(4096, s.size()))}});
        static const std::regex frame_re(R"((res://[^\n]+?):(\d+))");
        std::smatch match;
        if (std::regex_search(s, match, frame_re)) {
            m.set("file", match[1].str());
            m.set("line", std::stoi(match[2].str()));
            m.set("type", "stack");
        }
        entries_.push_back(std::move(m));
        if (entries_.size() > 512)
            entries_.pop_front();
    }

  public:
    void clear() {
        std::lock_guard<std::mutex> g(mu_);
        entries_.clear();
        partial_.clear();
    }
    void feed(std::string_view chunk) {
        std::lock_guard<std::mutex> g(mu_);
        partial_.append(chunk.data(), chunk.size());
        size_t pos = 0;
        for (;;) {
            size_t nl = partial_.find('\n', pos);
            if (nl == std::string::npos)
                break;
            push_line(std::string_view(partial_).substr(pos, nl - pos));
            pos = nl + 1;
        }
        if (pos > 0)
            partial_.erase(0, pos);
        if (partial_.size() > 65536) {
            push_line(partial_);
            partial_.clear();
        }
    }
    void flush() {
        std::lock_guard<std::mutex> g(mu_);
        if (!partial_.empty()) {
            push_line(partial_);
            partial_.clear();
        }
    }
    Json query(bool errors_only, int limit) {
        std::lock_guard<std::mutex> g(mu_);
        std::vector<Json> filtered;
        for (const auto &m : entries_) {
            if (!errors_only || m.str("type") != "output")
                filtered.push_back(m);
        }
        int keep = std::max(1, limit);
        size_t start = filtered.size() > static_cast<size_t>(keep)
                           ? filtered.size() - static_cast<size_t>(keep)
                           : 0;
        Json arr = Json::array();
        for (size_t i = start; i < filtered.size(); i++)
            arr.push(filtered[i]);
        return Json::object({{"entries", std::move(arr)}});
    }
};

// --- Subprocess runner for validate_script and project_cli ---

struct CliResult {
    bool success = false;
    std::string error;
    Json logs;
};

inline CliResult run_cli_process(const std::string &engine, const std::vector<std::string> &args,
                                 const std::string &cwd, int timeout_ms,
                                 const std::atomic<bool> &cancel) {
    LogBuffer logs;
    CliResult res;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log_r = nullptr, log_w = nullptr;
    if (!CreatePipe(&log_r, &log_w, &sa, 65536)) {
        res.error = "cannot create CLI pipe";
        res.logs = logs.query(false, 100);
        return res;
    }
    SetHandleInformation(log_r, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                OPEN_EXISTING, 0, nullptr);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul_in;
    si.StartupInfo.hStdOutput = log_w;
    si.StartupInfo.hStdError = log_w;
    HANDLE handles[] = {nul_in, log_w};
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<unsigned char> attr_buf(attr_size);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    PROCESS_INFORMATION pi{};
    std::wstring cmdline = build_win_cmdline(engine, args);
    std::wstring wexe = utf8_to_wide(engine);
    std::wstring wcwd = utf8_to_wide(cwd);
    bool ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attr_size) &&
              UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                        handles, sizeof(handles), nullptr, nullptr) &&
              CreateProcessW(wexe.c_str(), cmdline.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, wcwd.c_str(),
                             &si.StartupInfo, &pi);
    DWORD err_code = GetLastError();
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(log_w);
    CloseHandle(nul_in);
    if (!ok) {
        CloseHandle(log_r);
        res.error = "cannot start Godot CLI (Windows error " + std::to_string(err_code) + ")";
        res.logs = logs.query(false, 100);
        return res;
    }
    CloseHandle(pi.hThread);
    std::thread reader([&]() {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(log_r, buf, sizeof(buf), &n, nullptr) && n > 0)
            logs.feed(std::string_view(buf, n));
    });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool timed_out = false, cancelled = false;
    for (;;) {
        DWORD w = WaitForSingleObject(pi.hProcess, 50);
        if (w == WAIT_OBJECT_0)
            break;
        if (cancel.load()) {
            cancelled = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            break;
        }
    }
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    reader.join();
    CloseHandle(log_r);
    logs.flush();
    res.logs = logs.query(false, 100);
    if (cancelled)
        res.error = "cancelled";
    else if (timed_out)
        res.error = "CLI command timed out";
    else if (exit_code != 0)
        res.error = "exit status " + std::to_string(exit_code);
    else
        res.success = true;
    return res;
#else
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) {
        res.error = "pipe failed";
        res.logs = logs.query(false, 100);
        return res;
    }
    std::vector<std::string> argv_store;
    argv_store.push_back(engine);
    for (const auto &a : args)
        argv_store.push_back(a);
    std::vector<char *> argv;
    for (auto &s : argv_store)
        argv.push_back(s.data());
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        res.error = "fork failed";
        res.logs = logs.query(false, 100);
        return res;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, 0);
            if (devnull > 2)
                close(devnull);
        }
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        close(pfd[0]);
        close(pfd[1]);
        if (chdir(cwd.c_str()) != 0)
            _exit(127);
        execv(engine.c_str(), argv.data());
        _exit(127);
    }
    close(pfd[1]);
    std::thread reader([&]() {
        char buf[4096];
        for (;;) {
            ssize_t n = read(pfd[0], buf, sizeof(buf));
            if (n > 0)
                logs.feed(std::string_view(buf, static_cast<size_t>(n)));
            else if (n == 0 || errno != EINTR)
                break;
        }
    });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int status = 0;
    bool timed_out = false, cancelled = false;
    for (;;) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid)
            break;
        if (cancel.load()) {
            cancelled = true;
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    reader.join();
    close(pfd[0]);
    logs.flush();
    res.logs = logs.query(false, 100);
    if (cancelled)
        res.error = "cancelled";
    else if (timed_out)
        res.error = "CLI command timed out";
    else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        res.error = "exit status " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
    else
        res.success = true;
    return res;
#endif
}

// --- Managed debug game process with inherited JSON-line runtime pipes ---

class ManagedGame {
    struct Pending {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        Json reply;
    };

    std::shared_ptr<LogBuffer> logs_;
    std::function<void()> on_exit_;
    std::mutex mu_, write_mu_;
    std::unordered_map<std::string, std::shared_ptr<Pending>> pending_;
    std::atomic<bool> exited_{false};
    int64_t pid_ = 0;
    std::thread log_thread_, reply_thread_, wait_thread_;
#ifdef _WIN32
    HANDLE proc_ = nullptr;
    HANDLE job_ = nullptr;
    HANDLE to_game_ = nullptr;
    HANDLE from_game_ = nullptr;
    HANDLE log_read_ = nullptr;
#else
    pid_t child_ = -1;
    int to_game_ = -1;
    int from_game_ = -1;
    int log_read_ = -1;
#endif

    void wake_all_exited() {
        exited_.store(true);
        std::lock_guard<std::mutex> g(mu_);
        for (auto &[id, p] : pending_) {
            std::lock_guard<std::mutex> pg(p->mu);
            p->done = true;
            p->reply = Json::object({{"error", "game exited, check diagnostics"}});
            p->cv.notify_all();
        }
        pending_.clear();
    }

    void read_replies() {
        std::string buf;
        char chunk[16384];
        for (;;) {
#ifdef _WIN32
            DWORD n = 0;
            if (!ReadFile(from_game_, chunk, sizeof(chunk), &n, nullptr) || n == 0)
                break;
            buf.append(chunk, n);
#else
            ssize_t n = read(from_game_, chunk, sizeof(chunk));
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (n == 0)
                break;
            buf.append(chunk, static_cast<size_t>(n));
#endif
            if (buf.size() > (32u << 20))
                break;
            size_t pos = 0;
            for (;;) {
                size_t nl = buf.find('\n', pos);
                if (nl == std::string::npos)
                    break;
                try {
                    Json m = parse_json(std::string_view(buf).substr(pos, nl - pos));
                    std::string id = m.str("id");
                    std::shared_ptr<Pending> p;
                    {
                        std::lock_guard<std::mutex> g(mu_);
                        auto it = pending_.find(id);
                        if (it != pending_.end()) {
                            p = it->second;
                            pending_.erase(it);
                        }
                    }
                    if (p) {
                        std::lock_guard<std::mutex> pg(p->mu);
                        p->reply = std::move(m);
                        p->done = true;
                        p->cv.notify_all();
                    }
                } catch (...) {
                }
                pos = nl + 1;
            }
            if (pos > 0)
                buf.erase(0, pos);
        }
    }

  public:
    ManagedGame(std::shared_ptr<LogBuffer> logs, std::function<void()> on_exit)
        : logs_(std::move(logs)), on_exit_(std::move(on_exit)) {}

    ~ManagedGame() { stop(); }

    int64_t pid() const { return pid_; }

    void start(const std::string &engine, const std::string &root, const std::string &scene,
               bool headless) {
        std::vector<std::string> args = {"--path", root, "--script",
                                         "res://addons/godot_mcp/runtime.gd"};
        if (headless)
            args.push_back("--headless");
        if (!scene.empty()) {
            args.push_back("--");
            args.push_back(scene);
        }
        logs_->clear();
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE log_r = nullptr, log_w = nullptr;
        HANDLE in_r = nullptr, in_w = nullptr;
        HANDLE out_r = nullptr, out_w = nullptr;
        if (!CreatePipe(&log_r, &log_w, &sa, 65536) || !CreatePipe(&in_r, &in_w, &sa, 65536) ||
            !CreatePipe(&out_r, &out_w, &sa, 65536)) {
            if (log_r)
                CloseHandle(log_r);
            if (log_w)
                CloseHandle(log_w);
            if (in_r)
                CloseHandle(in_r);
            if (in_w)
                CloseHandle(in_w);
            if (out_r)
                CloseHandle(out_r);
            if (out_w)
                CloseHandle(out_w);
            throw std::runtime_error("cannot create game pipes");
        }
        SetHandleInformation(log_r, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                    OPEN_EXISTING, 0, nullptr);

        // Build child environment block inheriting current env + GODOT_MCP_* vars.
        std::wstring env_block;
        LPWCH env_raw = GetEnvironmentStringsW();
        if (env_raw) {
            for (const wchar_t *p = env_raw; *p; p += wcslen(p) + 1) {
                std::wstring entry(p);
                if (entry.rfind(L"GODOT_MCP_MANAGED=", 0) == 0 ||
                    entry.rfind(L"GODOT_MCP_INPUT=", 0) == 0 ||
                    entry.rfind(L"GODOT_MCP_OUTPUT=", 0) == 0)
                    continue;
                env_block += entry;
                env_block.push_back(L'\0');
            }
            FreeEnvironmentStringsW(env_raw);
        }
        env_block += L"GODOT_MCP_MANAGED=1";
        env_block.push_back(L'\0');
        env_block += L"GODOT_MCP_INPUT=" + std::to_wstring(reinterpret_cast<uintptr_t>(in_r));
        env_block.push_back(L'\0');
        env_block += L"GODOT_MCP_OUTPUT=" + std::to_wstring(reinterpret_cast<uintptr_t>(out_w));
        env_block.push_back(L'\0');
        env_block.push_back(L'\0');

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = nul_in;
        si.StartupInfo.hStdOutput = log_w;
        si.StartupInfo.hStdError = log_w;
        HANDLE handles[] = {nul_in, log_w, in_r, out_w};
        SIZE_T attr_size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
        std::vector<unsigned char> attr_buf(attr_size);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
        PROCESS_INFORMATION pi{};
        std::wstring cmdline = build_win_cmdline(engine, args);
        std::wstring wexe = utf8_to_wide(engine);
        std::wstring wcwd = utf8_to_wide(root);
        bool ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attr_size) &&
                  UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                            handles, sizeof(handles), nullptr, nullptr) &&
                  CreateProcessW(wexe.c_str(), cmdline.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT |
                                     EXTENDED_STARTUPINFO_PRESENT,
                                 env_block.data(), wcwd.c_str(), &si.StartupInfo, &pi);
        DWORD err_code = GetLastError();
        DeleteProcThreadAttributeList(si.lpAttributeList);
        CloseHandle(nul_in);
        CloseHandle(log_w);
        CloseHandle(in_r);
        CloseHandle(out_w);
        if (!ok) {
            CloseHandle(log_r);
            CloseHandle(in_w);
            CloseHandle(out_r);
            throw std::runtime_error("cannot start game (Windows error " +
                                     std::to_string(err_code) + ")");
        }
        CloseHandle(pi.hThread);
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
            jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
            AssignProcessToJobObject(job_, pi.hProcess);
        }
        proc_ = pi.hProcess;
        pid_ = static_cast<int64_t>(pi.dwProcessId);
        to_game_ = in_w;
        from_game_ = out_r;
        log_read_ = log_r;

        log_thread_ = std::thread([this]() {
            char buf[4096];
            DWORD n = 0;
            while (ReadFile(log_read_, buf, sizeof(buf), &n, nullptr) && n > 0)
                logs_->feed(std::string_view(buf, n));
            logs_->flush();
        });
        reply_thread_ = std::thread([this]() { read_replies(); });
        wait_thread_ = std::thread([this]() {
            WaitForSingleObject(proc_, INFINITE);
            wake_all_exited();
            if (on_exit_)
                on_exit_();
        });
#else
        int logp[2], inp[2], outp[2];
        if (pipe2(logp, O_CLOEXEC) != 0)
            throw std::runtime_error("pipe failed");
        if (pipe2(inp, O_CLOEXEC) != 0) {
            close(logp[0]);
            close(logp[1]);
            throw std::runtime_error("pipe failed");
        }
        if (pipe2(outp, O_CLOEXEC) != 0) {
            close(logp[0]);
            close(logp[1]);
            close(inp[0]);
            close(inp[1]);
            throw std::runtime_error("pipe failed");
        }
        std::vector<std::string> argv_store;
        argv_store.push_back(engine);
        for (const auto &a : args)
            argv_store.push_back(a);
        std::vector<char *> argv;
        for (auto &s : argv_store)
            argv.push_back(s.data());
        argv.push_back(nullptr);

        std::vector<std::string> env_store;
        if (environ) {
            for (char **e = environ; *e; ++e) {
                std::string_view sv(*e);
                if (sv.starts_with("GODOT_MCP_MANAGED="))
                    continue;
                env_store.emplace_back(sv);
            }
        }
        env_store.emplace_back("GODOT_MCP_MANAGED=1");
        std::vector<char *> envp;
        for (auto &s : env_store)
            envp.push_back(s.data());
        envp.push_back(nullptr);

        pid_t pid = fork();
        if (pid < 0) {
            close(logp[0]);
            close(logp[1]);
            close(inp[0]);
            close(inp[1]);
            close(outp[0]);
            close(outp[1]);
            throw std::runtime_error("fork failed");
        }
        if (pid == 0) {
            // Move child pipe ends above fd 4 so dup2 to 1,2,3,4 never collides.
            auto lift = [](int fd) {
                if (fd < 5) {
                    int nfd = fcntl(fd, F_DUPFD_CLOEXEC, 5);
                    if (nfd < 0)
                        _exit(127);
                    close(fd);
                    return nfd;
                }
                return fd;
            };
            int lw = lift(logp[1]);
            int ir = lift(inp[0]);
            int ow = lift(outp[1]);
            int devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) {
                dup2(devnull, 0);
                if (devnull > 4)
                    close(devnull);
            }
            dup2(lw, 1);
            dup2(lw, 2);
            dup2(ir, 3);
            dup2(ow, 4);
            // Clear FD_CLOEXEC on fds 3 and 4 so runtime.gd inherits them.
            fcntl(3, F_SETFD, 0);
            fcntl(4, F_SETFD, 0);
            if (chdir(root.c_str()) != 0)
                _exit(127);
            execve(engine.c_str(), argv.data(), envp.data());
            _exit(127);
        }
        close(logp[1]);
        close(inp[0]);
        close(outp[1]);
        child_ = pid;
        pid_ = static_cast<int64_t>(pid);
        to_game_ = inp[1];
        from_game_ = outp[0];
        log_read_ = logp[0];

        log_thread_ = std::thread([this]() {
            char buf[4096];
            for (;;) {
                ssize_t n = read(log_read_, buf, sizeof(buf));
                if (n > 0)
                    logs_->feed(std::string_view(buf, static_cast<size_t>(n)));
                else if (n == 0 || errno != EINTR)
                    break;
            }
            logs_->flush();
        });
        reply_thread_ = std::thread([this]() { read_replies(); });
        wait_thread_ = std::thread([this]() {
            int st = 0;
            while (waitpid(child_, &st, 0) < 0 && errno == EINTR) {
            }
            wake_all_exited();
            if (on_exit_)
                on_exit_();
        });
#endif
    }

    Json request(const std::string &tool, const Json &args, const std::atomic<bool> &cancel,
                 int timeout_ms = 120000) {
        if (exited_.load())
            throw std::runtime_error("game exited, check diagnostics");
        std::string id = random_hex(12);
        std::string line =
            dump_json(Json::object({{"id", id}, {"tool", tool}, {"args", args}})) + "\n";
        if (line.size() > 65536)
            throw std::runtime_error("game command exceeds 64 KiB");
        auto p = std::make_shared<Pending>();
        {
            std::lock_guard<std::mutex> g(mu_);
            if (exited_.load())
                throw std::runtime_error("game exited, check diagnostics");
            pending_[id] = p;
        }
        bool write_ok = false;
        {
            std::lock_guard<std::mutex> wg(write_mu_);
            if (!exited_.load()) {
#ifdef _WIN32
                size_t off = 0;
                write_ok = true;
                while (off < line.size()) {
                    DWORD n = 0;
                    if (!WriteFile(to_game_, line.data() + off,
                                   static_cast<DWORD>(line.size() - off), &n, nullptr) ||
                        n == 0) {
                        write_ok = false;
                        break;
                    }
                    off += n;
                }
#else
                size_t off = 0;
                write_ok = true;
                while (off < line.size()) {
                    ssize_t n = write(to_game_, line.data() + off, line.size() - off);
                    if (n < 0) {
                        if (errno == EINTR)
                            continue;
                        write_ok = false;
                        break;
                    }
                    if (n == 0) {
                        write_ok = false;
                        break;
                    }
                    off += static_cast<size_t>(n);
                }
#endif
            }
        }
        if (!write_ok) {
            std::lock_guard<std::mutex> g(mu_);
            pending_.erase(id);
            throw std::runtime_error("game pipe closed");
        }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::unique_lock<std::mutex> lk(p->mu);
        while (!p->done) {
            if (cancel.load()) {
                std::lock_guard<std::mutex> g(mu_);
                pending_.erase(id);
                throw std::runtime_error("cancelled");
            }
            if (p->cv.wait_for(lk, std::chrono::milliseconds(50)) == std::cv_status::timeout &&
                std::chrono::steady_clock::now() >= deadline) {
                std::lock_guard<std::mutex> g(mu_);
                pending_.erase(id);
                throw std::runtime_error("game command timed out");
            }
        }
        if (const auto *err = p->reply.find("error"); err && err->is_string() && !err->s.empty())
            throw std::runtime_error(err->s);
        const auto *res = p->reply.find("result");
        if (!res || !res->is_object())
            throw std::runtime_error("missing bridge result");
        return *res;
    }

    void stop() {
        bool already = exited_.exchange(true);
        (void)already;
#ifdef _WIN32
        if (proc_)
            TerminateProcess(proc_, 1);
        {
            std::lock_guard<std::mutex> wg(write_mu_);
            if (to_game_) {
                CloseHandle(to_game_);
                to_game_ = nullptr;
            }
        }
#else
        if (child_ > 0)
            kill(child_, SIGKILL);
        {
            std::lock_guard<std::mutex> wg(write_mu_);
            if (to_game_ >= 0) {
                close(to_game_);
                to_game_ = -1;
            }
        }
#endif
        if (wait_thread_.joinable())
            wait_thread_.join();
        if (reply_thread_.joinable())
            reply_thread_.join();
        if (log_thread_.joinable())
            log_thread_.join();
#ifdef _WIN32
        if (from_game_) {
            CloseHandle(from_game_);
            from_game_ = nullptr;
        }
        if (log_read_) {
            CloseHandle(log_read_);
            log_read_ = nullptr;
        }
        if (proc_) {
            CloseHandle(proc_);
            proc_ = nullptr;
        }
        if (job_) {
            CloseHandle(job_);
            job_ = nullptr;
        }
#else
        if (from_game_ >= 0) {
            close(from_game_);
            from_game_ = -1;
        }
        if (log_read_ >= 0) {
            close(log_read_);
            log_read_ = -1;
        }
        child_ = -1;
#endif
        wake_all_exited();
    }
};

} // namespace mcp
