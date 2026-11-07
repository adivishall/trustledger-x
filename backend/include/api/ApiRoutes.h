#pragma once
// ===========================================================================
// TETL — api/ApiRoutes.h
//
// Maps documented endpoints (docs/API.md) to the services. All input is
// validated here (or by services throwing std::invalid_argument) and every
// response is a JSON object {"ok":true,"data":...} or
// {"ok":false,"error":"human message"} for uniformity.
//
// Endpoints:
//   GET  /api/health
//   GET  /api/transactions            ?search&type&from&to&sort&order&page&pageSize
//   GET  /api/transactions/summary
//   GET  /api/transactions/{id}
//   POST /api/transactions
//   GET  /api/integrity/status        (latest report, also signals self-check state)
//   POST /api/integrity/verify        (runs a fresh verification)
//   GET  /api/integrity/reports?limit=
//   GET  /api/integrity/reports/{id}
//   GET  /api/alerts?status=
//   POST /api/alerts/{id}/resolve     {note}
//   GET  /api/analytics/overview?from&to&type
//   GET  /api/analytics/timeseries?from&to&type
//   GET  /api/analytics/distribution?from&to
//   GET  /api/settings                (runtime-safe config; no secrets)
// ===========================================================================

#include "api/HttpServer.h"

namespace tetl {

struct ServerContext;

class ApiRoutes {
public:
    explicit ApiRoutes(ServerContext& ctx) : m_ctx(ctx) {}

    HttpResponse dispatch(const HttpRequest& req);

private:
    HttpResponse handle(const HttpRequest& req);   // throws on bad input
    ServerContext& m_ctx;
};

} // namespace tetl
