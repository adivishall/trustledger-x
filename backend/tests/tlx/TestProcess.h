#pragma once
// TrustLedger X — tests/tlx/TestProcess.h
// Helpers for tests that need a separate process (signals, the real CLI) or a
// raw TCP client (the HTTP server). POSIX only, like the server itself.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

extern char** environ;

namespace tlxtest {

struct Child {
    pid_t pid{-1};
    int outFd{-1};   // child's stdout+stderr
};

// Spawns `argv` with the current environment, minus `unset`, plus `set`.
inline Child spawnProcess(const std::vector<std::string>& argv, const std::map<std::string, std::string>& set = {},
                          const std::vector<std::string>& unset = {}) {
    std::vector<std::string> envStore;
    for (char** e = environ; e && *e; ++e) {
        const std::string kv(*e);
        const std::string key = kv.substr(0, kv.find('='));
        bool skip = set.count(key) > 0;
        for (const auto& u : unset) skip = skip || key == u;
        if (!skip) envStore.push_back(kv);
    }
    for (const auto& [k, v] : set) envStore.push_back(k + "=" + v);
    std::vector<char*> envp;
    for (auto& s : envStore) envp.push_back(s.data());
    envp.push_back(nullptr);
    std::vector<std::string> argStore = argv;
    std::vector<char*> args;
    for (auto& s : argStore) args.push_back(s.data());
    args.push_back(nullptr);

    int fds[2];
    if (::pipe(fds) != 0) return {};
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, args[0], &fa, nullptr, args.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);
    ::close(fds[1]);
    if (rc != 0) {
        ::close(fds[0]);
        return {};
    }
    return {pid, fds[0]};
}

// Reads one line (without '\n') from fd, or "" on timeout/EOF.
inline std::string readLine(int fd, int timeoutMs) {
    std::string line;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd p{fd, POLLIN, 0};
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (::poll(&p, 1, static_cast<int>(left > 0 ? left : 0)) <= 0) break;
        char c;
        if (::read(fd, &c, 1) != 1) break;
        if (c == '\n') return line;
        line.push_back(c);
    }
    return line;
}

// Reads everything until EOF or timeout.
inline std::string readAll(int fd, int timeoutMs) {
    std::string out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    char buf[4096];
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd p{fd, POLLIN, 0};
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (::poll(&p, 1, static_cast<int>(left > 0 ? left : 0)) <= 0) break;
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) break;
        out.append(buf, static_cast<std::size_t>(n));
    }
    return out;
}

// Waits for the child; returns true if it exited within the timeout.
inline bool waitExit(pid_t pid, int timeoutMs, int& status) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

inline void killAndReap(pid_t pid) {
    ::kill(pid, SIGKILL);
    int st = 0;
    ::waitpid(pid, &st, 0);
}

// ---- raw HTTP client ---------------------------------------------------------
inline int connectLocal(int port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
        ::close(fd);
        return -1;
    }
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    return fd;
}

inline bool sendRaw(int fd, const std::string& data) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, flags);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

struct RawResponse {
    int status{0};
    std::string head;
    std::string body;
    bool connected{false};
};

inline RawResponse parseRaw(const std::string& raw) {
    RawResponse r;
    r.connected = true;
    const auto end = raw.find("\r\n\r\n");
    r.head = raw.substr(0, end);
    if (end != std::string::npos) r.body = raw.substr(end + 4);
    if (raw.rfind("HTTP/1.1 ", 0) == 0 && raw.size() >= 12) r.status = std::atoi(raw.substr(9, 3).c_str());
    return r;
}

// Sends a complete raw request and reads the full response (Connection: close).
inline RawResponse rawRequest(int port, const std::string& request, int timeoutMs = 5000) {
    const int fd = connectLocal(port);
    if (fd < 0) return {};
    sendRaw(fd, request);
    const std::string raw = readAll(fd, timeoutMs);
    ::close(fd);
    return parseRaw(raw);
}

inline RawResponse httpGet(int port, const std::string& target, int timeoutMs = 5000) {
    return rawRequest(port, "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", timeoutMs);
}

} // namespace tlxtest
