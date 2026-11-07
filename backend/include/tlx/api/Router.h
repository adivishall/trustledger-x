#pragma once
// ===========================================================================
// TrustLedger X — api/Router.h
//
// A small table-driven HTTP router for the v2 API. Routes are DATA
// (method + pattern + required permission + handler), replacing the long
// if/else chain style of the legacy ApiRoutes.cpp. Patterns support named
// segments: "/transactions/:id/approve".
//
// Security is declarative: a route either is public or names the Permission
// it requires; the router authenticates the bearer token and checks the
// permission BEFORE the handler runs, so a handler cannot forget it.
// ===========================================================================

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "api/HttpServer.h"
#include "tlx/domain/Enums.h"
#include "tlx/domain/Security.h"
#include "util/Json.h"

namespace tlx {

struct RouteContext {
    const tetl::HttpRequest& request;
    std::map<std::string, std::string> pathParams;
    std::optional<User> user;          // set for authenticated routes
    std::string token;
    tetl::json::Value body;            // parsed JSON body (object) or null

    const std::string& param(const std::string& name) const;
    std::string query(const std::string& name, const std::string& fallback = "") const;
    std::int64_t queryInt(const std::string& name, std::int64_t fallback) const;
    const User& actor() const;
};

class Router {
public:
    using Handler = std::function<tetl::HttpResponse(RouteContext&)>;
    using Authenticator = std::function<User(const std::string& token)>;

    enum class Access { Public, Authenticated, Permission };

    void add(const std::string& method, const std::string& pattern, Handler handler);                  // public
    void addAuthenticated(const std::string& method, const std::string& pattern, Handler handler);     // any signed-in user
    void addProtected(const std::string& method, const std::string& pattern, Permission perm, Handler handler);

    void setAuthenticator(Authenticator auth) { m_auth = std::move(auth); }
    // Returns nullopt when no route matches the path (caller may fall back).
    std::optional<tetl::HttpResponse> dispatch(const tetl::HttpRequest& req) const;
    std::size_t routeCount() const noexcept { return m_routes.size(); }

private:
    struct Route {
        std::string method;
        std::vector<std::string> segments;
        Access access;
        Permission permission;
        Handler handler;
    };
    static std::vector<std::string> split(const std::string& path);
    void addRoute(const std::string& method, const std::string& pattern, Access access, Permission perm, Handler h);

    std::vector<Route> m_routes;
    Authenticator m_auth;
};

// JSON response helpers used by every handler.
tetl::HttpResponse ok(tetl::json::Value data, int status = 200);
tetl::HttpResponse fail(int status, const std::string& code, const std::string& message);

} // namespace tlx
