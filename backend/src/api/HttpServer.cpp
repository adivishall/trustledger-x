// TETL / TrustLedger X — api/HttpServer.cpp
//
// Accept loop + fixed worker pool. See the lifecycle notes in HttpServer.h.
#include "api/HttpServer.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace tetl {

namespace {

// ---------------------------------------------------------------------------
// Process-wide signal plumbing. The handler does exactly one thing: write one
// byte to the stop pipe of the server that currently owns signal handling.
// write() is async-signal-safe; the fd is read from a lock-free atomic.
// ---------------------------------------------------------------------------
static_assert(std::atomic<int>::is_always_lock_free, "signal handler needs a lock-free atomic<int>");
std::atomic<int> g_signalWriteFd{-1};
std::atomic<bool> g_signalOwned{false};

extern "C" void tetlStopSignalHandler(int) {
    const int savedErrno = errno;
    const int fd = g_signalWriteFd.load(std::memory_order_relaxed);
    if (fd >= 0) {
        const char b = 'S';
        const ssize_t n = ::write(fd, &b, 1);
        (void)n;   // pipe full means a wakeup is already pending
    }
    errno = savedErrno;
}

} // namespace

// Installs SIGINT/SIGTERM -> stop pipe and SIGPIPE -> ignore from listen()
// until run() returns; restores the previous dispositions afterwards.
class HttpServer::SignalGuard {
public:
    explicit SignalGuard(int stopWriteFd) {
        bool expected = false;
        if (!g_signalOwned.compare_exchange_strong(expected, true)) {
            throw std::runtime_error("another HttpServer is already handling SIGINT/SIGTERM in this process");
        }
        g_signalWriteFd.store(stopWriteFd);
        struct sigaction sa;
        std::memset(&sa, 0, sizeof(sa));
        sa.sa_handler = tetlStopSignalHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;   // no SA_RESTART: poll() returns EINTR, the loop then sees the pipe
        ::sigaction(SIGINT, &sa, &m_oldInt);
        ::sigaction(SIGTERM, &sa, &m_oldTerm);
        struct sigaction ign;
        std::memset(&ign, 0, sizeof(ign));
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        ::sigaction(SIGPIPE, &ign, &m_oldPipe);
    }
    ~SignalGuard() {
        ::sigaction(SIGINT, &m_oldInt, nullptr);
        ::sigaction(SIGTERM, &m_oldTerm, nullptr);
        ::sigaction(SIGPIPE, &m_oldPipe, nullptr);
        g_signalWriteFd.store(-1);
        g_signalOwned.store(false);
    }
    SignalGuard(const SignalGuard&) = delete;
    SignalGuard& operator=(const SignalGuard&) = delete;

private:
    struct sigaction m_oldInt {};
    struct sigaction m_oldTerm {};
    struct sigaction m_oldPipe {};
};

namespace {

void setCloexec(int fd) {
    const int flags = ::fcntl(fd, F_GETFD);
    if (flags >= 0) ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

void setNonBlocking(int fd, bool on) {
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0) return;
    ::fcntl(fd, F_SETFL, on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
}

void setTimeout(int fd, int option, int ms) {
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = static_cast<decltype(tv.tv_usec)>((ms % 1000) * 1000);
    ::setsockopt(fd, SOL_SOCKET, option, &tv, sizeof(tv));
}

void prepareClientSocket(int fd, const HttpServerOptions& o) {
    setCloexec(fd);
    setNonBlocking(fd, false);   // BSD/macOS: accepted sockets inherit O_NONBLOCK from the listener
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    setTimeout(fd, SO_RCVTIMEO, o.readTimeoutMs);
    setTimeout(fd, SO_SNDTIMEO, o.writeTimeoutMs);
}

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

bool sendAll(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, kSendFlags);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;   // error or SO_SNDTIMEO expired
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

void drainPipe(int fd) {
    char buf[64];
    while (::read(fd, buf, sizeof(buf)) > 0) {
    }
}

std::string headerValue(const std::map<std::string, std::string>& headers, const std::string& name) {
    const auto it = headers.find(name);   // keys are stored lower-cased
    return it == headers.end() ? "" : it->second;
}

// Decodes %XX escapes. '+' becomes a space only in query strings.
bool urlDecode(const std::string& in, std::string& out, bool plusIsSpace) {
    out.clear();
    out.reserve(in.size());
    const auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%') {
            if (i + 2 >= in.size()) return false;
            const int hi = hexVal(in[i + 1]);
            const int lo = hexVal(in[i + 2]);
            if (hi < 0 || lo < 0) return false;
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else if (plusIsSpace && in[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(in[i]);
        }
    }
    return true;
}

const char* statusText(int status) {
    switch (status) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 422: return "Unprocessable Entity";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 503: return "Service Unavailable";
        default: return status >= 500 ? "Server Error" : "Response";
    }
}

std::string stripCrLf(std::string s) {
    for (char& c : s) {
        if (c == '\r' || c == '\n') c = ' ';
    }
    return s;
}

void sendSimple(int fd, int status, const std::string& body, const char* extraHeaders = "") {
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + statusText(status) + "\r\n";
    head += "Content-Type: application/json; charset=utf-8\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    head += extraHeaders;
    head += "Connection: close\r\n\r\n";
    if (sendAll(fd, head) && !body.empty()) sendAll(fd, body);
}

using Clock = std::chrono::steady_clock;

// Waits until fd is readable or the deadline passes. Returns false on timeout.
bool waitReadable(int fd, Clock::time_point deadline) {
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0) return false;
        pollfd p{fd, POLLIN, 0};
        const int r = ::poll(&p, 1, static_cast<int>(left));
        if (r > 0) return true;
        if (r == 0) return false;
        if (errno != EINTR) return false;
    }
}

} // namespace

// ===========================================================================
HttpResponse HttpServer::jsonResponse(int status, const std::string& body) {
    HttpResponse r;
    r.status = status;
    r.body = body;
    return r;
}

HttpResponse HttpServer::errorResponse(int status, const std::string& userMessage) {
    std::string escaped;
    escaped.reserve(userMessage.size() + 8);
    for (char c : userMessage) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            escaped.push_back('\\');
            escaped.push_back(c);
        } else if (uc >= 0x20) {
            escaped.push_back(c);
        } else {
            escaped.append("\\u00" + std::string(1, "0123456789abcdef"[(uc >> 4) & 0xF]) +
                           std::string(1, "0123456789abcdef"[uc & 0xF]));
        }
    }
    return jsonResponse(status, "{\"ok\":false,\"error\":\"" + escaped + "\"}");
}

HttpServer::HttpServer(std::string bindAddress, int port, std::string allowedOrigin, Handler handler,
                       HttpServerOptions options)
    : m_bindAddress(std::move(bindAddress)),
      m_port(port),
      m_allowedOrigin(std::move(allowedOrigin)),
      m_handler(std::move(handler)),
      m_options(options) {
    if (m_options.workerThreads == 0) m_options.workerThreads = 1;
    if (m_options.readTimeoutMs <= 0) m_options.readTimeoutMs = 10'000;
    if (m_options.writeTimeoutMs <= 0) m_options.writeTimeoutMs = 10'000;
    if (m_options.shutdownGraceMs < 0) m_options.shutdownGraceMs = 0;
    if (::pipe(m_stopPipe) != 0) throw std::runtime_error("pipe() failed");
    for (int fd : m_stopPipe) {
        setCloexec(fd);
        setNonBlocking(fd, true);
    }
}

HttpServer::~HttpServer() {
    // run() joins its workers before returning, so none can be alive here
    // unless run() is still executing on another thread: stop and wait for it
    // is the caller's job (destroying a running server is a programming error).
    m_signals.reset();   // restore signal dispositions BEFORE the pipe they write to is closed
    closeListener();
    for (int& fd : m_stopPipe) {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
}

void HttpServer::closeListener() noexcept {
    if (m_listenFd >= 0) {
        ::close(m_listenFd);
        m_listenFd = -1;
    }
}

void HttpServer::requestStop() noexcept {
    m_stop.store(true);
    const int fd = m_stopPipe[1];
    if (fd >= 0) {
        const char b = 'X';
        const ssize_t n = ::write(fd, &b, 1);
        (void)n;
    }
}

void HttpServer::listen() {
    if (m_listenFd >= 0) return;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) throw std::runtime_error("socket() failed");
    setCloexec(fd);
    int yes = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(m_port));
    if (m_bindAddress.empty() || m_bindAddress == "0.0.0.0") {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, m_bindAddress.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        throw std::runtime_error("invalid bind address: " + m_bindAddress);
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        throw std::runtime_error("bind() failed on port " + std::to_string(m_port) +
                                 " (is another server already running?)");
    }
    if (::listen(fd, 128) != 0) {
        ::close(fd);
        throw std::runtime_error("listen() failed");
    }
    setNonBlocking(fd, true);   // accept() never blocks; readiness comes from poll()
    sockaddr_in bound{};
    socklen_t len = sizeof(bound);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &len) == 0) m_boundPort.store(ntohs(bound.sin_port));
    if (m_options.installSignalHandlers && !m_signals) {
        try {
            m_signals = std::make_unique<SignalGuard>(m_stopPipe[1]);
        } catch (...) {
            ::close(fd);
            throw;
        }
    }
    m_listenFd = fd;
}

void HttpServer::rejectConnection(int fd, int status, const char* message) noexcept {
    try {
        setTimeout(fd, SO_SNDTIMEO, 200);
        sendSimple(fd, status, std::string("{\"ok\":false,\"error\":\"") + message + "\"}", "Retry-After: 1\r\n");
    } catch (...) {
    }
    ::shutdown(fd, SHUT_WR);
    ::close(fd);
}

void HttpServer::run() {
    if (m_running.exchange(true)) throw std::runtime_error("HttpServer::run() is already active");
    try {
        listen();
    } catch (...) {
        m_running.store(false);
        throw;
    }

    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_draining = false;
    }
    for (std::size_t i = 0; i < m_options.workerThreads; ++i) m_workers.emplace_back([this] { workerLoop(); });

    // ---- accept loop -------------------------------------------------------
    while (!m_stop.load()) {
        pollfd fds[2] = {{m_listenFd, POLLIN, 0}, {m_stopPipe[0], POLLIN, 0}};
        const int r = ::poll(fds, 2, -1);
        if (r < 0) {
            if (errno == EINTR) continue;   // a signal: its byte is now in the pipe
            break;                          // unexpected poll failure: shut down cleanly
        }
        if (fds[1].revents != 0) break;     // stop requested (requestStop or signal)
        if (fds[0].revents & (POLLERR | POLLNVAL)) break;
        if (!(fds[0].revents & POLLIN)) continue;
        for (;;) {
            sockaddr_in peer{};
            socklen_t peerLen = sizeof(peer);
            const int fd = ::accept(m_listenFd, reinterpret_cast<sockaddr*>(&peer), &peerLen);
            if (fd < 0) {
                if (errno == EINTR || errno == ECONNABORTED) continue;
                if (errno == EMFILE || errno == ENFILE) {
                    // Out of descriptors: back off briefly instead of spinning on poll().
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                break;   // EAGAIN: nothing more pending
            }
            prepareClientSocket(fd, m_options);
            bool queued = false;
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (m_queue.size() < m_options.maxQueuedConnections) {
                    m_queue.push_back(fd);
                    queued = true;
                }
            }
            if (queued) {
                m_queueCv.notify_one();
            } else {
                m_rejected.fetch_add(1);
                rejectConnection(fd, 503, "server busy, retry shortly");
            }
        }
    }

    // ---- shutdown ----------------------------------------------------------
    closeListener();   // new connections are refused from here on
    std::deque<int> notStarted;
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_draining = true;
        notStarted.swap(m_queue);
    }
    m_queueCv.notify_all();
    for (int fd : notStarted) {
        m_rejected.fetch_add(1);
        rejectConnection(fd, 503, "server is shutting down");
    }
    {
        std::unique_lock<std::mutex> lock(m_queueMutex);
        m_idleCv.wait_for(lock, std::chrono::milliseconds(m_options.shutdownGraceMs),
                          [this] { return m_inFlightFds.empty(); });
        // Grace period over: unblock any socket I/O still in progress. The
        // fds are still owned (open) by their workers because a worker removes
        // its fd from this set under the same mutex BEFORE closing it.
        for (int fd : m_inFlightFds) ::shutdown(fd, SHUT_RDWR);
    }
    for (auto& t : m_workers) t.join();   // includes any handler still running
    m_workers.clear();

    m_signals.reset();     // restore the previous SIGINT/SIGTERM/SIGPIPE dispositions
    drainPipe(m_stopPipe[0]);
    m_stop.store(false);   // the object may run() again
    m_running.store(false);
}

void HttpServer::workerLoop() {
    for (;;) {
        int fd = -1;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait(lock, [this] { return m_draining || !m_queue.empty(); });
            if (m_queue.empty()) return;   // draining and no work left
            fd = m_queue.front();
            m_queue.pop_front();
            m_inFlightFds.insert(fd);
            m_active.fetch_add(1);
        }
        try {
            handleConnection(fd);
        } catch (...) {
            // handleConnection already converts handler errors to 500; this
            // only guards against allocation failures and the like.
        }
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_inFlightFds.erase(fd);
            m_active.fetch_sub(1);
        }
        ::shutdown(fd, SHUT_WR);
        ::close(fd);
        m_idleCv.notify_all();
    }
}

// Reads one request, dispatches it and writes the response. Never closes fd
// (the worker that owns it does).
void HttpServer::handleConnection(int fd) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_options.readTimeoutMs);
    std::string buf;
    buf.reserve(4096);
    std::size_t headerEnd = std::string::npos;
    char chunk[4096];

    // ---- read head -----------------------------------------------------------
    while (headerEnd == std::string::npos && buf.size() < 16384) {
        if (!waitReadable(fd, deadline)) {
            sendSimple(fd, 408, "{\"ok\":false,\"error\":\"request timeout\"}");
            return;
        }
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        buf.append(chunk, static_cast<std::size_t>(n));
        headerEnd = buf.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) {
        sendSimple(fd, 431, "{\"ok\":false,\"error\":\"headers too large\"}");
        return;
    }

    // ---- parse request line --------------------------------------------------
    HttpRequest req;
    const std::size_t lineEnd = buf.find("\r\n");
    const std::string reqLine = buf.substr(0, lineEnd);
    const std::size_t sp1 = reqLine.find(' ');
    const std::size_t sp2 = sp1 == std::string::npos ? std::string::npos : reqLine.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) {
        sendSimple(fd, 400, "{\"ok\":false,\"error\":\"malformed request line\"}");
        return;
    }
    req.method = reqLine.substr(0, sp1);
    const std::string target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
    // Only origin-form targets ("/path?query"); no absolute-form or "*".
    if (target.empty() || target[0] != '/') {
        sendSimple(fd, 400, "{\"ok\":false,\"error\":\"malformed request target\"}");
        return;
    }
    const std::size_t q = target.find('?');
    const std::string rawPath = q == std::string::npos ? target : target.substr(0, q);
    if (!urlDecode(rawPath, req.path, false) || req.path.find('\0') != std::string::npos) {
        sendSimple(fd, 400, "{\"ok\":false,\"error\":\"malformed path\"}");
        return;
    }
    if (q != std::string::npos) {
        const std::string query = target.substr(q + 1);
        std::size_t start = 0;
        while (start < query.size()) {
            const std::size_t amp = query.find('&', start);
            const std::size_t endp = (amp == std::string::npos) ? query.size() : amp;
            const std::string pairStr = query.substr(start, endp - start);
            const std::size_t eq = pairStr.find('=');
            std::string key, value;
            if (eq == std::string::npos) {
                urlDecode(pairStr, key, true);
            } else {
                urlDecode(pairStr.substr(0, eq), key, true);
                urlDecode(pairStr.substr(eq + 1), value, true);
            }
            if (key.size() <= 256 && value.size() <= 4096) req.params[std::move(key)] = std::move(value);
            if (amp == std::string::npos) break;
            start = amp + 1;
        }
    }

    // ---- headers -------------------------------------------------------------
    std::size_t pos = lineEnd + 2;
    while (pos < headerEnd) {
        const std::size_t eol = buf.find("\r\n", pos);
        if (eol == std::string::npos || eol > headerEnd) break;
        const std::string line = buf.substr(pos, eol - pos);
        pos = eol + 2;
        const std::size_t c = line.find(':');
        if (c == std::string::npos) continue;
        std::string key = line.substr(0, c);
        std::string value = line.substr(c + 1);
        for (char& ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
        if (key.size() <= 256 && value.size() <= 4096) req.headers[key] = std::move(value);
    }
    if (!headerValue(req.headers, "transfer-encoding").empty()) {
        // Chunked bodies are not supported; refusing avoids request-smuggling ambiguity.
        sendSimple(fd, 501, "{\"ok\":false,\"error\":\"chunked request bodies are not supported\"}");
        return;
    }

    // ---- body ----------------------------------------------------------------
    std::size_t contentLength = 0;
    const std::string cl = headerValue(req.headers, "content-length");
    if (!cl.empty()) {
        char* endp = nullptr;
        errno = 0;
        const unsigned long long v = std::strtoull(cl.c_str(), &endp, 10);
        const bool bad = endp == cl.c_str() || *endp != '\0' || errno == ERANGE;
        if (bad || v > (4ULL * 1024 * 1024)) {
            sendSimple(fd, bad ? 400 : 413, "{\"ok\":false,\"error\":\"invalid content length\"}");
            return;
        }
        contentLength = static_cast<std::size_t>(v);
    }
    std::size_t have = buf.size() - (headerEnd + 4);
    while (have < contentLength) {
        if (!waitReadable(fd, deadline)) {
            sendSimple(fd, 408, "{\"ok\":false,\"error\":\"request timeout\"}");
            return;
        }
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;   // client disconnected mid-body (or socket shut down at stop)
        buf.append(chunk, static_cast<std::size_t>(n));
        have += static_cast<std::size_t>(n);
    }
    req.body = buf.substr(headerEnd + 4, contentLength);

    const std::string allowOrigin = m_allowedOrigin.empty() ? "*" : m_allowedOrigin;

    // ---- CORS preflight --------------------------------------------------------
    if (req.method == "OPTIONS") {
        const std::string head = "HTTP/1.1 204 No Content\r\n"
                                 "Access-Control-Allow-Origin: " + allowOrigin + "\r\n"
                                 "Access-Control-Allow-Methods: GET, POST, PUT, OPTIONS\r\n"
                                 "Access-Control-Allow-Headers: Content-Type, Authorization, Idempotency-Key\r\n"
                                 "Connection: close\r\n"
                                 "Content-Length: 0\r\n\r\n";
        sendAll(fd, head);
        return;
    }

    // ---- dispatch --------------------------------------------------------------
    HttpResponse res;
    try {
        res = m_handler(req);
    } catch (...) {
        sendSimple(fd, 500, "{\"ok\":false,\"error\":\"internal server error\"}");
        return;
    }
    std::string head = "HTTP/1.1 " + std::to_string(res.status) + " " + statusText(res.status) + "\r\n" +
                       "Content-Type: " + stripCrLf(res.contentType) + "\r\n" +
                       "Access-Control-Allow-Origin: " + allowOrigin + "\r\n" +
                       "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n"
                       "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n";
    for (const auto& [name, value] : res.headers) head += stripCrLf(name) + ": " + stripCrLf(value) + "\r\n";
    head += "Content-Length: " + std::to_string(res.body.size()) + "\r\nConnection: close\r\n\r\n";
    if (sendAll(fd, head) && !res.body.empty()) sendAll(fd, res.body);
}

} // namespace tetl
