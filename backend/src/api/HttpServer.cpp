// TETL — api/HttpServer.cpp
#include "api/HttpServer.h"

#include <netinet/in.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

namespace tetl {

static std::atomic<int> g_sigFlag{0};  // TU-local signal flag for run()

static void sigHandler(int) {
    g_sigFlag = 1;
}

HttpResponse HttpServer::jsonResponse(int status, const std::string& body) {
    HttpResponse r;
    r.status = status;
    r.body = body;
    return r;
}

HttpResponse HttpServer::errorResponse(int status, const std::string& userMessage) {
    // Minimal but correct JSON string escaping for the message text.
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

HttpServer::HttpServer(std::string bindAddress, int port,
                       std::string allowedOrigin, Handler handler)
    : m_bindAddress(std::move(bindAddress)),
      m_port(port),
      m_allowedOrigin(std::move(allowedOrigin)),
      m_handler(std::move(handler)) {}

HttpServer::~HttpServer() {
    if (m_listenFd >= 0) ::close(m_listenFd);
}

void HttpServer::requestStop() noexcept {
    m_stop = true;
    if (m_listenFd >= 0) {
        ::shutdown(m_listenFd, SHUT_RDWR);  // unblock accept()
    }
}

void HttpServer::run() {
    m_listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (m_listenFd < 0) {
        throw std::runtime_error("socket() failed");
    }
    int yes = 1;
    ::setsockopt(m_listenFd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(m_port));
    if (m_bindAddress.empty() || m_bindAddress == "0.0.0.0") {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, m_bindAddress.c_str(), &addr.sin_addr) != 1) {
        throw std::runtime_error("invalid bind address: " + m_bindAddress);
    }
    if (::bind(m_listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        throw std::runtime_error("bind() failed on port " + std::to_string(m_port) +
                                 " (is another server already running?)");
    }
    if (::listen(m_listenFd, 16) != 0) {
        throw std::runtime_error("listen() failed");
    }

    std::signal(SIGINT, sigHandler);
    std::signal(SIGTERM, sigHandler);
    std::signal(SIGPIPE, SIG_IGN);

    while (!m_stop && g_sigFlag.load() == 0) {
        sockaddr_in peer{};
        socklen_t peerLen = sizeof(peer);
        const int fd = ::accept(m_listenFd, reinterpret_cast<sockaddr*>(&peer), &peerLen);
        if (fd < 0) {
            if (m_stop || g_sigFlag.load() != 0) break;
            continue;  // transient accept error
        }
        std::thread([this, fd] { handleConnection(fd); }).detach();
    }

    ::close(m_listenFd);
    m_listenFd = -1;
}

namespace {

std::string headerValue(const std::map<std::string, std::string>& headers,
                        const std::string& name) {
    for (const auto& kv : headers) {
        std::string k = kv.first;
        for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (k == name) return kv.second;
    }
    return "";
}

bool urlDecode(const std::string& in, std::string& out) {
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
            if (i + 2 >= in.size() + 0 && i + 2 >= in.size() + 1) return false;
            if (i + 2 >= in.size()) return false;
            const int hi = hexVal(in[i + 1]);
            const int lo = hexVal(in[i + 2]);
            if (hi < 0 || lo < 0) return false;
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else if (in[i] == '+') {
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
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 422: return "Unprocessable Entity";
        case 431: return "Request Header Fields Too Large";
        case 503: return "Service Unavailable";
        default: return status >= 500 ? "Server Error" : "Response";
    }
}

void sendAll(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
        if (n <= 0) return;
        sent += static_cast<std::size_t>(n);
    }
}

void sendResponse(int fd, int status, const std::string& contentType,
                  const std::string& body) {
    static constexpr const char* kStatusTexts[] = {
        "OK", "Created", "", "", "Bad Request", "", "Forbidden", "Not Found",
        "Method Not Allowed", "", "", "", "", "", "", "Internal Server Error",
    };
    const char* text = "Response";
    if (status == 200) text = "OK";
    else if (status == 201) text = "Created";
    else if (status == 400) text = "Bad Request";
    else if (status == 404) text = "Not Found";
    else if (status == 405) text = "Method Not Allowed";
    else if (status == 409) text = "Conflict";
    else if (status == 500) text = "Internal Server Error";
    (void)kStatusTexts;

    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + text + "\r\n";
    head += "Content-Type: " + contentType + "\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    head += "Connection: close\r\n\r\n";
    sendAll(fd, head);
    if (!body.empty()) sendAll(fd, body);
}

} // namespace

void HttpServer::handleConnection(int fd) {
    // ---- read head ---------------------------------------------------------
    std::string buf;
    buf.reserve(4096);
    std::size_t headerEnd = std::string::npos;
    char chunk[4096];

    while (headerEnd == std::string::npos && buf.size() < 16384) {
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) { ::close(fd); return; }
        buf.append(chunk, static_cast<std::size_t>(n));
        headerEnd = buf.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) {
        sendResponse(fd, 431, "application/json", "{\"ok\":false,\"error\":\"headers too large\"}");
        ::close(fd);
        return;
    }

    // ---- parse request line ------------------------------------------------
    HttpRequest req;
    {
        const std::size_t lineEnd = buf.find("\r\n");
        const std::string reqLine = buf.substr(0, lineEnd);
        const std::size_t sp1 = reqLine.find(' ');
        const std::size_t sp2 = reqLine.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos) {
            ::close(fd);
            return;
        }
        req.method = reqLine.substr(0, sp1);
        const std::string target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);

        const std::size_t q = target.find('?');
        const std::string rawPath = q == std::string::npos ? target : target.substr(0, q);
        if (!urlDecode(rawPath, req.path)) { ::close(fd); return; }

        if (q != std::string::npos) {
            const std::string query = target.substr(q + 1);
            std::size_t start = 0;
            while (start < query.size()) {
                const std::size_t amp = query.find('&', start);
                std::size_t endp = (amp == std::string::npos) ? query.size() : amp;
                std::string pairStr = query.substr(start, endp - start);
                const std::size_t eq = pairStr.find('=');
                std::string key, value;
                if (eq == std::string::npos) {
                    urlDecode(pairStr, key);
                } else {
                    urlDecode(pairStr.substr(0, eq), key);
                    urlDecode(pairStr.substr(eq + 1), value);
                }
                // clamp single keys to sane sizes
                if (key.size() <= 256 && value.size() <= 4096) {
                    req.params[std::move(key)] = std::move(value);
                }
                if (amp == std::string::npos) break;
                start = amp + 1;
            }
        }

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
            while (!value.empty() && value.front() == ' ') value.erase(value.begin());
            if (key.size() <= 256 && value.size() <= 4096) {
                req.headers[key] = std::move(value);
            }
        }
    }

    // ---- read body ---------------------------------------------------------
    std::size_t contentLength = 0;
    const std::string cl = headerValue(req.headers, "content-length");
    if (!cl.empty()) {
        char* endp = nullptr;
        const unsigned long long v = std::strtoull(cl.c_str(), &endp, 10);
        if (endp == cl.c_str() || v > (4ULL * 1024 * 1024)) {
            sendResponse(fd, v > (4ULL * 1024 * 1024) ? 413 : 400, "application/json",
                         "{\"ok\":false,\"error\":\"invalid content length\"}");
            ::close(fd);
            return;
        }
        contentLength = static_cast<std::size_t>(v);
    }
    std::size_t have = buf.size() - (headerEnd + 4);
    while (have < contentLength) {
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) { ::close(fd); return; }   // client disconnected mid-body
        buf.append(chunk, static_cast<std::size_t>(n));
        have += static_cast<std::size_t>(n);
        if (have > contentLength) break;       // pipelined data: trim below
    }
    if (have >= contentLength) {
        req.body = buf.substr(headerEnd + 4, contentLength);
    } else {
        ::close(fd);
        return;
    }

    // ---- CORS preflight ----------------------------------------------------
    if (req.method == "OPTIONS") {
        std::string head =
            "HTTP/1.1 204 No Content\r\n"
            "Access-Control-Allow-Origin: " + (m_allowedOrigin.empty() ? "*" : m_allowedOrigin) + "\r\n"
            "Access-Control-Allow-Methods: GET, POST, PUT, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Content-Type, Authorization, Idempotency-Key\r\n"
            "Connection: close\r\n"
            "Content-Length: 0\r\n\r\n";
        sendAll(fd, head);
        ::close(fd);
        return;
    }

    // ---- dispatch ----------------------------------------------------------
    try {
        const HttpResponse res = m_handler(req);
        std::string head = "HTTP/1.1 " + std::to_string(res.status) + " " + statusText(res.status) +
                           "\r\nContent-Type: " + res.contentType + "\r\n" +
                           "Access-Control-Allow-Origin: " + (m_allowedOrigin.empty() ? "*" : m_allowedOrigin) + "\r\n" +
                           "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n" +
                           "Content-Length: " + std::to_string(res.body.size()) + "\r\nConnection: close\r\n\r\n";
        sendAll(fd, head);
        if (!res.body.empty()) sendAll(fd, res.body);
    } catch (...) {
        sendResponse(fd, 500, "application/json",
                     "{\"ok\":false,\"error\":\"internal server error\"}");
    }
    ::close(fd);
}

} // namespace tetl
