#pragma once
// ===========================================================================
// TrustLedger X — api/TlxApi.h
//
// HTTP API v2 (/api/v2/...). Thin layer: parse input -> call ONE service
// method under the platform mutex -> serialize. All business rules live in
// the services; all authorization rules are declared on the routes.
// Full endpoint list: docs/API.md.
// ===========================================================================

#include "api/HttpServer.h"
#include "tlx/api/Router.h"

namespace tlx {

class Platform;

class TlxApi {
public:
    explicit TlxApi(Platform& platform);
    // Never throws: every error becomes a JSON {ok:false, code, error}.
    tetl::HttpResponse handle(const tetl::HttpRequest& req);
    std::size_t routeCount() const noexcept { return m_router.routeCount(); }

private:
    void registerRoutes();
    Platform& m_platform;
    Router m_router;
};

} // namespace tlx
