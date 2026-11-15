#pragma once
// ===========================================================================
// api/StaticFiles.h — contained static-file delivery for the built dashboard.
//
// Security contract (regression-tested in tests/tlx/test_http.cpp):
//   * The root is canonicalised once (symlinks resolved) at construction.
//   * The request path (already URL-decoded by HttpServer) is split into
//     segments; a request is refused (404) when it contains a NUL or control
//     byte, a backslash, an empty segment ("//"), "." or "..", a dot-file
//     segment, or is longer than 1024 bytes. Because every segment is a
//     plain relative name, joining can never replace the root (the
//     std::filesystem "absolute right-hand side" rule that caused B1).
//   * The candidate is resolved with canonical() (symlinks followed) and must
//     still lie inside the canonical root, compared component by component.
//   * Only regular files are served; directories, FIFOs, sockets and devices
//     are refused. The file is opened with O_NOFOLLOW and re-checked with
//     fstat() so a swap after the check cannot redirect the read.
//   * Files whose names look like runtime secrets or databases (.key, .pem,
//     .sqlite*, .db, .tlxbak, .jsonl, demo-credentials.txt) are never served.
//   * Unknown extension-less paths fall back to index.html (single-page app
//     routes); a missing file WITH an extension is a 404, not HTML.
//   * Error bodies never contain filesystem paths.
// ===========================================================================

#include "api/HttpServer.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace tetl {

class StaticFileServer {
public:
    // Throws std::runtime_error when `root` is not an existing directory
    // containing index.html.
    explicit StaticFileServer(const std::string& root);

    HttpResponse serve(const HttpRequest& req) const;

    // Resolution step only (no I/O beyond metadata); nullopt = refuse (404).
    // Exposed for tests.
    std::optional<std::filesystem::path> resolve(const std::string& decodedPath) const;

    const std::filesystem::path& root() const noexcept { return m_root; }

    static constexpr std::uintmax_t kMaxFileBytes = 32ULL * 1024 * 1024;

private:
    std::filesystem::path m_root;   // canonical
    std::filesystem::path m_index;  // canonical root / index.html
};

// True when `child` equals `parent` or lies below it, comparing path
// components (both should already be canonical).
bool pathIsWithin(const std::filesystem::path& child, const std::filesystem::path& parent);

} // namespace tetl
