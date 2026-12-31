#pragma once
#include "value.h"
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace gd {
class Transport {
    int input = -1, output = -1;
    pid_t child = -1;
    void open(int in, int out) {
        input = in;
        output = out;
        for (int fd : {in, out}) {
            if (fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) < 0)
                throw Error("Cannot open IPC");
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
    }

  public:
    bool active() const { return input >= 0; }
    void open_runtime() { open(3, 4); }
    void start(string exe, string root, string engine) {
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

    int read_some(char *buf, size_t len) {
        auto n = read(input, buf, len);
        if (n < 0 && (errno == EAGAIN || errno == EINTR))
            return -1;
        return n > 0 ? int(n) : 0;
    }
    size_t write_some(const char *buf, size_t len) {
        auto n = write(output, buf, len);
        if (n < 0 && (errno == EAGAIN || errno == EINTR))
            return 0;
        if (n <= 0)
            throw Error("MCP pipe closed");
        return size_t(n);
    }
};
} // namespace gd
