#pragma once
// ===========================================================================
// TETL / TrustLedger X — api/HttpServer.h
//
// Why a tiny hand-rolled HTTP server instead of Crow?
//   Crow pulls in ASIO/Boost and adds a build-system dependency that a
//   college Windows machine would struggle with; the API surface is a set of
//   JSON endpoints, so a small RFC-7230-subset server keeps the project
//   buildable with just CMake + OpenSSL + SQLite. No TLS, no compression, no
//   HTTP/2: the TrustLedger X server binds to 127.0.0.1 and is meant for use
//   on the same machine (docs/LOCAL_MAC_SETUP.md).
//
// Supports: GET/POST/PUT/OPTIONS, headers (case-insensitive), bodies up to
// 4 MiB, Connection: close. CORS: one allowed origin, no credentials.
//
// Lifecycle:
//   * listen() binds; port() then reports the bound port (port 0 = any).
//   * run() serves until requestStop() or (optionally) SIGINT/SIGTERM. The
//     accept loop poll()s the listening socket together with a self-pipe, so
//     a signal or stop request wakes it immediately; no extra request needed.
//     The signal handler only write()s one byte (async-signal-safe).
//   * Connections are handled by a FIXED pool of worker threads fed by a
//     bounded queue. When the queue is full the client gets 503 + Retry-After.
//   * Every client socket has read/write timeouts and a whole-request
//     deadline, so a slow or idle client cannot hold a worker forever.
//   * On stop: the listening socket is closed (new connections are refused),
//     queued-but-unstarted connections get 503, in-flight requests get
//     `shutdownGraceMs` to finish, then their sockets are shut down so
//     blocked I/O returns, and EVERY worker is joined. run() returns only
//     after the last worker has exited, so nothing the handler uses (e.g.
//     the database) can be touched after run() returns.
//   * Signal handling (if enabled) is installed by listen(), so a SIGINT or
//     SIGTERM that arrives between listen() and run() is queued in the pipe
//     and run() returns at once, cleanly, instead of the process being killed
//     by the default action. Previous dispositions are restored when run()
//     returns (or when a server that never ran is destroyed), so the server
//     can be started again in the same process.
// ===========================================================================

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace tetl {

struct HttpRequest {
    std::string method;
    std::string path;                            // URL-decoded, without query string
    std::map<std::string, std::string> params;   // parsed query params
    std::map<std::string, std::string> headers;  // keys lower-cased
    std::string body;
};

struct HttpResponse {
    int status{200};
    std::string contentType{"application/json; charset=utf-8"};
    std::string body;
    // Extra response headers (e.g. Retry-After). CR/LF are stripped on output.
    std::vector<std::pair<std::string, std::string>> headers;
};

struct HttpServerOptions {
    std::size_t workerThreads = 16;        // fixed pool; >= 1
    std::size_t maxQueuedConnections = 64; // accepted but not yet handled; beyond -> 503
    int readTimeoutMs = 10'000;            // per recv() and for the whole request head+body
    int writeTimeoutMs = 10'000;           // per send()
    int shutdownGraceMs = 5'000;           // in-flight requests may finish within this
    bool installSignalHandlers = true;     // SIGINT/SIGTERM stop run(); SIGPIPE ignored
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;

    HttpServer(std::string bindAddress, int port, std::string allowedOrigin, Handler handler,
               HttpServerOptions options = {});
    ~HttpServer();
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    // Binds, listens and (if enabled) installs SIGINT/SIGTERM handling.
    // Throws std::runtime_error on failure. Idempotent.
    void listen();
    // The bound port (valid after listen()); useful with port 0.
    int port() const noexcept { return m_boundPort.load(); }

    // Serves until a stop is requested; calls listen() first if needed.
    // Returns after all workers have been joined and all sockets closed.
    void run();

    // Thread-safe and async-signal-safe (writes one byte to a pipe).
    void requestStop() noexcept;

    // Observability (tests, health): connections currently being handled.
    std::size_t activeConnections() const noexcept { return m_active.load(); }
    std::size_t rejectedConnections() const noexcept { return m_rejected.load(); }

    static HttpResponse jsonResponse(int status, const std::string& body);
    static HttpResponse errorResponse(int status, const std::string& userMessage);

private:
    class SignalGuard;   // defined in HttpServer.cpp
    void workerLoop();
    void handleConnection(int fd);
    void rejectConnection(int fd, int status, const char* message) noexcept;
    void closeListener() noexcept;

    std::string m_bindAddress;
    int m_port;
    std::string m_allowedOrigin;
    Handler m_handler;
    HttpServerOptions m_options;

    std::atomic<int> m_boundPort{0};
    int m_listenFd{-1};
    int m_stopPipe[2]{-1, -1};      // [0] read end polled by run(), [1] written by requestStop()
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_running{false};
    std::unique_ptr<SignalGuard> m_signals;   // active from listen() until run() returns

    // Worker pool and bounded connection queue.
    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;    // workers wait for work
    std::condition_variable m_idleCv;     // run() waits for in-flight requests
    std::deque<int> m_queue;
    bool m_draining{false};               // guarded by m_queueMutex
    std::set<int> m_inFlightFds;          // guarded by m_queueMutex
    std::vector<std::thread> m_workers;
    std::atomic<std::size_t> m_active{0};
    std::atomic<std::size_t> m_rejected{0};
};

} // namespace tetl
