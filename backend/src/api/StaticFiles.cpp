// api/StaticFiles.cpp — see the security contract in api/StaticFiles.h.
#include "api/StaticFiles.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace tetl {

namespace fs = std::filesystem;

namespace {

HttpResponse notFound() {
    HttpResponse r;
    r.status = 404;
    r.body = "{\"ok\":false,\"error\":\"not found\"}";
    return r;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string contentTypeFor(const fs::path& p) {
    const std::string ext = lower(p.extension().string());
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".json") return "application/json";
    if (ext == ".webmanifest") return "application/manifest+json";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".woff") return "font/woff";
    if (ext == ".txt") return "text/plain; charset=utf-8";
    if (ext == ".map") return "application/json";
    return "application/octet-stream";
}

// Names that must never leave the server even if someone copies them into
// the static directory by mistake.
bool isForbiddenName(const std::string& name) {
    const std::string n = lower(name);
    if (n == "demo-credentials.txt") return true;
    static const std::array<const char*, 9> suffixes = {".key", ".pem", ".p12", ".sqlite", ".sqlite-wal",
                                                         ".sqlite-shm", ".db", ".tlxbak", ".jsonl"};
    for (const char* s : suffixes) {
        const std::string suf(s);
        if (n.size() >= suf.size() && n.compare(n.size() - suf.size(), suf.size(), suf) == 0) return true;
    }
    return false;
}

// Splits "/a/b/c" into {"a","b","c"}; returns false for anything unsafe.
// A single trailing slash ("/route/") is tolerated.
bool splitSafe(const std::string& path, std::vector<std::string>& out) {
    out.clear();
    if (path.empty() || path[0] != '/' || path.size() > 1024) return false;
    for (char c : path) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || uc == 0x7f || c == '\\') return false;   // NUL, control bytes, backslash
    }
    std::string body = path.substr(1);
    if (!body.empty() && body.back() == '/') body.pop_back();
    if (body.empty()) return true;   // "/" -> index
    std::size_t start = 0;
    while (true) {
        const std::size_t slash = body.find('/', start);
        const std::string seg = body.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (seg.empty() || seg == "." || seg == ".." || seg[0] == '.') return false;   // "//", traversal, dot-files
        out.push_back(seg);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

} // namespace

bool pathIsWithin(const fs::path& child, const fs::path& parent) {
    // Component-wise prefix test: "/srv/app" is NOT within "/srv/ap", which a
    // naive string-prefix comparison would accept.
    auto c = child.begin();
    const auto ce = child.end();
    for (auto p = parent.begin(); p != parent.end(); ++p) {
        if (c == ce || *c != *p) return false;
        ++c;
    }
    return true;
}

StaticFileServer::StaticFileServer(const std::string& root) {
    std::error_code ec;
    const fs::path canon = fs::canonical(fs::path(root), ec);
    if (ec || !fs::is_directory(canon, ec)) {
        throw std::runtime_error("TLX_STATIC_DIR is not an existing directory");
    }
    m_root = canon;
    m_index = m_root / "index.html";
    if (!fs::is_regular_file(m_index, ec)) throw std::runtime_error("TLX_STATIC_DIR has no index.html (run the frontend build)");
}

std::optional<fs::path> StaticFileServer::resolve(const std::string& decodedPath) const {
    std::vector<std::string> segments;
    if (!splitSafe(decodedPath, segments)) return std::nullopt;
    if (segments.empty()) return m_index;
    for (const auto& s : segments) {
        if (isForbiddenName(s)) return std::nullopt;
    }

    fs::path candidate = m_root;
    for (const auto& s : segments) candidate /= s;   // every segment is relative: root cannot be replaced

    std::error_code ec;
    const fs::file_status lst = fs::symlink_status(candidate, ec);
    if (ec || !fs::exists(lst)) {
        // Not on disk. Extension-less paths are client-side routes -> index.html.
        if (segments.back().find('.') == std::string::npos) return m_index;
        return std::nullopt;
    }
    const fs::path real = fs::canonical(candidate, ec);   // resolves every symlink in the chain
    if (ec) return std::nullopt;                          // dangling symlink, permission problem, ...
    if (!pathIsWithin(real, m_root)) return std::nullopt; // symlink escape
    if (!fs::is_regular_file(fs::status(real, ec)) || ec) return std::nullopt;   // dir, FIFO, socket, device
    if (isForbiddenName(real.filename().string())) return std::nullopt;         // symlink renamed a secret
    return real;
}

HttpResponse StaticFileServer::serve(const HttpRequest& req) const {
    if (req.method != "GET") return notFound();
    const auto path = resolve(req.path);
    if (!path) return notFound();

    int flags = O_RDONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;   // `path` is canonical: a symlink here means it was swapped after resolve()
#endif
#ifdef O_NONBLOCK
    flags |= O_NONBLOCK;   // never block on a FIFO swapped in after resolve()
#endif
    const int fd = ::open(path->c_str(), flags);
    if (fd < 0) return notFound();
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || static_cast<std::uintmax_t>(st.st_size) > kMaxFileBytes) {
        ::close(fd);
        return notFound();
    }
    HttpResponse r;
    r.body.resize(static_cast<std::size_t>(st.st_size));
    std::size_t got = 0;
    while (got < r.body.size()) {
        const ssize_t n = ::read(fd, &r.body[got], r.body.size() - got);
        if (n <= 0) break;
        got += static_cast<std::size_t>(n);
    }
    ::close(fd);
    if (got != r.body.size()) return notFound();
    r.contentType = contentTypeFor(*path);
    return r;
}

} // namespace tetl
