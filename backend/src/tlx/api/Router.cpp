// TrustLedger X — api/Router.cpp
#include "tlx/api/Router.h"

#include "tlx/core/Errors.h"

namespace tlx {

using tetl::json::Value;

const std::string& RouteContext::param(const std::string& name) const {
    const auto it = pathParams.find(name);
    if (it == pathParams.end()) throw ValidationException("Missing path parameter '" + name + "'.");
    return it->second;
}

std::string RouteContext::query(const std::string& name, const std::string& fallback) const {
    const auto it = request.params.find(name);
    return it == request.params.end() || it->second.empty() ? fallback : it->second;
}

std::int64_t RouteContext::queryInt(const std::string& name, std::int64_t fallback) const {
    const std::string v = query(name);
    if (v.empty()) return fallback;
    try {
        std::size_t used = 0;
        const std::int64_t n = std::stoll(v, &used);
        if (used != v.size()) throw std::invalid_argument("trailing");
        return n;
    } catch (const std::exception&) {
        throw ValidationException("Query parameter '" + name + "' must be an integer.");
    }
}

const User& RouteContext::actor() const {
    if (!user) throw AuthenticationException("Sign in required.");
    return *user;
}

std::vector<std::string> Router::split(const std::string& path) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        const std::string seg = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!seg.empty()) out.push_back(seg);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return out;
}

void Router::addRoute(const std::string& method, const std::string& pattern, Access access, Permission perm, Handler h) {
    m_routes.push_back(Route{method, split(pattern), access, perm, std::move(h)});
}

void Router::add(const std::string& method, const std::string& pattern, Handler handler) {
    addRoute(method, pattern, Access::Public, Permission::ViewTransactions, std::move(handler));
}

void Router::addAuthenticated(const std::string& method, const std::string& pattern, Handler handler) {
    addRoute(method, pattern, Access::Authenticated, Permission::ViewTransactions, std::move(handler));
}

void Router::addProtected(const std::string& method, const std::string& pattern, Permission perm, Handler handler) {
    addRoute(method, pattern, Access::Permission, perm, std::move(handler));
}

std::optional<tetl::HttpResponse> Router::dispatch(const tetl::HttpRequest& req) const {
    const auto segments = split(req.path);
    bool pathMatched = false;
    for (const Route& r : m_routes) {
        if (r.segments.size() != segments.size()) continue;
        std::map<std::string, std::string> params;
        bool match = true;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const std::string& pat = r.segments[i];
            if (!pat.empty() && pat[0] == ':') params[pat.substr(1)] = segments[i];
            else if (pat != segments[i]) { match = false; break; }
        }
        if (!match) continue;
        pathMatched = true;
        if (r.method != req.method) continue;

        RouteContext ctx{req, std::move(params), std::nullopt, "", Value()};
        if (r.access != Access::Public) {
            const auto it = req.headers.find("authorization");
            if (it != req.headers.end() && it->second.rfind("Bearer ", 0) == 0) ctx.token = it->second.substr(7);
            if (!m_auth) throw AuthenticationException("Authentication is not configured.");
            ctx.user = m_auth(ctx.token);
            if (r.access == Access::Permission && !ctx.user->can(r.permission)) {
                throw AuthorizationException(std::string("Your role does not permit '") + toString(r.permission) + "'.");
            }
        }
        if (!req.body.empty()) {
            ctx.body = tetl::json::parse(req.body);
            if (!ctx.body.isObject()) throw ValidationException("Request body must be a JSON object.");
        } else {
            ctx.body = Value::object();
        }
        return r.handler(ctx);
    }
    if (pathMatched) return fail(405, "method_not_allowed", "Method not allowed for this endpoint.");
    return std::nullopt;
}

tetl::HttpResponse ok(Value data, int status) {
    Value o = Value::object();
    o.set("ok", Value(true));
    o.set("data", std::move(data));
    tetl::HttpResponse r;
    r.status = status;
    r.body = o.serialize();
    return r;
}

tetl::HttpResponse fail(int status, const std::string& code, const std::string& message) {
    Value o = Value::object();
    o.set("ok", Value(false));
    o.set("code", Value(code));
    o.set("error", Value(message));
    tetl::HttpResponse r;
    r.status = status;
    r.body = o.serialize();
    return r;
}

} // namespace tlx
