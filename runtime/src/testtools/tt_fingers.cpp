// SPDX-License-Identifier: GPL-3.0-or-later
// Test tooling: scripted fingers from a FIFO ([test] fingers, env NXRT_TEST_FINGERS), for a desktop run with no touch screen (nxrt/tt.h
// has the line commands). The FIFO is opened read-write and non-blocking, so a writer never waits for the game and the game never waits
// for a writer; a partial line stays pending until its newline arrives. POSIX only: on Windows fingers_on() is false.
#include <cstdio>
#include <cstring>
#include <string>

#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/screenshot.h"
#include "nxrt/tt.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace nxrt::tt {

namespace {

constexpr const char* kTag = "tt";

struct Lines {
    LineHandlerFn handler = nullptr;
    void* user = nullptr;
    int fd = -2;               // -2 not opened yet, -1 none
    std::string pending;       // read, not yet taken (a partial line, or lines past a full poll)
};
Lines& L() {
    static Lines l;
    return l;
}

const std::string& fifo_path() {
    static const std::string p = config_get_str("test", "fingers", "");
    return p;
}

}  // namespace

bool fingers_on() {
#ifdef _WIN32
    return false;
#else
    return !fifo_path().empty();
#endif
}

void set_line_handler(LineHandlerFn fn, void* user) {
    L().handler = fn;
    L().user = user;
}

size_t poll_fingers(FingerCmd* out, size_t max) {
#ifdef _WIN32
    (void)out;
    (void)max;
    return 0;
#else
    Lines& l = L();
    if (l.fd == -2) {
        l.fd = fingers_on() ? ::open(fifo_path().c_str(), O_RDWR | O_NONBLOCK) : -1;
        if (fingers_on()) NXLOG_I(kTag, "scripted fingers: %s%s", fifo_path().c_str(), l.fd < 0 ? " (cannot open)" : "");
    }
    if (l.fd < 0) return 0;
    char buf[1024];
    for (ssize_t n; (n = ::read(l.fd, buf, sizeof buf)) > 0;) l.pending.append(buf, static_cast<size_t>(n));
    size_t got = 0;
    for (size_t nl; got < max && (nl = l.pending.find('\n')) != std::string::npos; l.pending.erase(0, nl + 1)) {
        const std::string line = l.pending.substr(0, nl);
        if (line.rfind("shot ", 0) == 0) {
            if (!screenshot::request(line.c_str() + 5, false)) NXLOG_W(kTag, "scripted fingers: no screenshot provider for '%s'", line.c_str() + 5);
        } else if (line.rfind("x ", 0) == 0) {
            if (l.handler) l.handler(line.c_str() + 2, l.user);
            else NXLOG_W(kTag, "scripted fingers: no line handler for '%s'", line.c_str());
        } else {
            FingerCmd c;
            unsigned long long id = 0;
            if (std::sscanf(line.c_str(), "finger %c %llu %f %f", &c.kind, &id, &c.u, &c.v) == 4 && std::strchr("dmu", c.kind)) {
                c.id = id;
                out[got++] = c;
            } else if (!line.empty()) {
                NXLOG_W(kTag, "scripted fingers: unknown line '%s'", line.c_str());
            }
        }
    }
    return got;
#endif
}

}  // namespace nxrt::tt
