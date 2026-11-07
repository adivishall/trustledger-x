#pragma once
// ===========================================================================
// TETL — api/HttpServer.h
//
// Why a tiny hand-rolled HTTP server instead of Crow?
//   Crow pulls in ASIO/Boost and adds a build-system dependency that a
//   college Windows machine would struggle with; TETL's API surface is a
//   dozen JSON endpoints, so a ~300-line RFC-7230-subset server keeps the
//   project buildable with just CMake + OpenSSL + SQLite. Documented in
//   docs/ARCHITECTURE.md with the limitation list (no TLS, no compression,
//   no HTTP/2 — it is a LAN-only demo backend).
//
// Supports: GET/POST/PUT/OPTIONS, headers (case-insensitive), bodies up to
// 1 MiB, keep-alive disabled (Connection: close for simplicity), numeric and
// time-bounded reads. CORS: one allowed origin, no credentials, reflected
// only on /api/* preflights.
// ===========================================================================

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace tetl {

struct HttpRequest {
    std::string method;
    std::string path;                            // without query string
    std::map<std::string, std::string> params;   // parsed query params
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    int status{200};
    std::string contentType{"application/json; charset=utf-8"};
    std::string body;
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;

    HttpServer(std::string bindAddress, int port,
               std::string allowedOrigin, Handler handler);
    ~HttpServer();

    // Blocks, accepting connections until requestStop() or SIGINT handler.
    // Returns when the accept loop exits. Throws std::runtime_error when the
    // socket cannot be created/bound.
    void run();
    void requestStop() noexcept;

    static HttpResponse jsonResponse(int status, const std::string& body);
    static HttpResponse errorResponse(int status, const std::string& userMessage);

private:
    void handleConnection(int fd);

    std::string m_bindAddress;
    int m_port;
    std::string m_allowedOrigin;
    Handler m_handler;
    std::atomic<bool> m_stop{false};
    int m_listenFd{-1};
};

} // namespace tetl
