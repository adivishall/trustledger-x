#pragma once
// ===========================================================================
// TrustLedger X — api/TlxApi.h
//
// HTTP API v2 (/api/v2/...). Thin layer: parse input -> call ONE service
// method under the platform mutex -> serialize. All business rules live in
// the services; all authorization rules are declared on the routes.
// Full endpoint list: docs/API.md.
// ===========================================================================

#include <atomic>
#include "api/HttpServer.h"
#include "tlx/api/Router.h"
#include "tlx/services/LoginRateLimiter.h"

namespace tlx {

class Platform;

class TlxApi {
public:
    explicit TlxApi(Platform& platform, LoginRateLimitPolicy loginPolicy = {});
    // Never throws: every error becomes a JSON {ok:false, code, error}.
    tetl::HttpResponse handle(const tetl::HttpRequest& req);
    std::size_t routeCount() const noexcept { return m_router.routeCount(); }

    const LoginRateLimiter& loginLimiter() const noexcept { return m_loginLimiter; }

    // Reported by GET /health so the dashboard can hide the original TETL
    // logger page when the server runs without it. Set once before serving.
    void setLegacyLoggerEnabled(bool enabled) noexcept { m_legacyLogger.store(enabled); }

private:
    void registerRoutes();
    // POST /auth/login: rate-limited, and PBKDF2 runs OUTSIDE the platform
    // mutex (only the two short database steps take it).
    tetl::HttpResponse login(const tetl::HttpRequest& req);
    Platform& m_platform;
    Router m_router;
    LoginRateLimiter m_loginLimiter;
    std::atomic<bool> m_legacyLogger{false};
};

} // namespace tlx
