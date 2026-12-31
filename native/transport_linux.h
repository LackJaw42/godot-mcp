#pragma once
#include "value.h"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace gd {
class Transport {
    int input = -1, output = -1;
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
    void shutdown() {
        if (output >= 0)
            close(output);
        if (input >= 0)
            close(input);
        input = output = -1;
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
