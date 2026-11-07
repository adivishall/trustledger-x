// TrustLedger X — backend/src/main.cpp
//
// One server process exposes:
//   /api/v2/*   TrustLedger X platform (accounts, approvals, integrity,
//               forensics, evidence, offline sync, analytics)
//   /api/*      the ORIGINAL TETL logger API, unchanged (backward compatible)
//   /*          the built React dashboard, when TLX_STATIC_DIR is set
//
// CLI utilities: `tlx` (platform), `tetl` (legacy), `tlx-verify` (auditor).
#include "api/ApiRoutes.h"
#include "api/HttpServer.h"
#include "api/ServerContext.h"
#include "repositories/AuditRepository.h"
#include "repositories/TransactionRepository.h"
#include "services/EncryptionManager.h"
#include "tlx/api/TlxApi.h"
#include "tlx/services/Platform.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;

std::string envOr(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v && *v ? std::string(v) : fallback;
}

bool hasFlag(int argc, char** argv, const char* flag) {
    for (int i = 1; i < argc; ++i) if (std::string(argv[i]) == flag) return true;
    return false;
}

std::string contentTypeFor(const fs::path& p) {
    const std::string ext = p.extension().string();
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".js") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".json") return "application/json";
    if (ext == ".woff2") return "font/woff2";
    return "application/octet-stream";
}

// Serves the built single-page app. Rejects any path containing "..".
tetl::HttpResponse serveStatic(const std::string& root, const tetl::HttpRequest& req) {
    tetl::HttpResponse r;
    if (req.method != "GET" || req.path.find("..") != std::string::npos) {
        r.status = 404;
        r.body = "{\"ok\":false,\"error\":\"not found\"}";
        return r;
    }
    fs::path p = fs::path(root) / (req.path == "/" ? "index.html" : req.path.substr(1));
    if (!fs::is_regular_file(p)) p = fs::path(root) / "index.html";   // SPA fallback
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        r.status = 404;
        r.body = "{\"ok\":false,\"error\":\"static file not found\"}";
        return r;
    }
    r.body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    r.contentType = contentTypeFor(p);
    return r;
}

} // namespace

int main(int argc, char** argv) {
    if (hasFlag(argc, argv, "--help")) {
        std::cout << "TrustLedger X server\n\n"
                     "Environment:\n"
                     "  TLX_DATA_DIR            platform data directory (default data/tlx)\n"
                     "  TLX_WITNESS_DIRS        comma-separated witness directories (default <data>/witnesses/witness-1)\n"
                     "  TLX_WITNESS_QUORUM      witnesses required per checkpoint (default 1)\n"
                     "  TLX_PII_KEY             64-hex AES key for PII (default: generated key file)\n"
                     "  TLX_STATIC_DIR          serve the built dashboard from this directory\n"
                     "  TETL_PORT               port (default 8080)\n"
                     "  TETL_CORS_ORIGIN        allowed browser origin (default http://localhost:5173)\n"
                     "  TETL_ENCRYPTION_KEY[_FILE], TETL_DB_PATH, TETL_DATA_DIR  legacy TETL logger settings\n";
        return 0;
    }
    try {
        const int port = std::stoi(envOr("TETL_PORT", "8080"));
        const std::string cors = envOr("TETL_CORS_ORIGIN", "http://localhost:5173");
        const std::string staticDir = envOr("TLX_STATIC_DIR", "");

        // ---- TrustLedger X platform -------------------------------------
        tlx::Platform platform(tlx::PlatformConfig::fromEnvironment());
        tlx::TlxApi api(platform);

        // ---- legacy TETL logger (optional: needs its original key) -------
        std::unique_ptr<tetl::EncryptionManager> legacyCrypto;
        std::unique_ptr<tetl::ServerContext> legacyCtx;
        std::unique_ptr<tetl::ApiRoutes> legacyRoutes;
        try {
            legacyCrypto = std::make_unique<tetl::EncryptionManager>(tetl::EncryptionManager::fromEnvironment());
            tetl::Database db(envOr("TETL_DB_PATH", "data/financial_log.sqlite"));
            tetl::TransactionRepository::initializeSchema(db);
            tetl::AuditRepository::initializeSchema(db);
            legacyCtx = std::make_unique<tetl::ServerContext>(std::move(db), *legacyCrypto, envOr("TETL_DATA_DIR", "data"),
                                                              envOr("TETL_OPENING_BALANCE_PAISE", "0"));
            legacyRoutes = std::make_unique<tetl::ApiRoutes>(*legacyCtx);
        } catch (const std::exception& e) {
            std::cerr << "Legacy TETL logger disabled: " << e.what() << "\n";
        }

        tetl::HttpServer server("127.0.0.1", port, cors, [&](const tetl::HttpRequest& req) -> tetl::HttpResponse {
            if (req.path.rfind("/api/v2/", 0) == 0 || req.path == "/api/v2") return api.handle(req);
            if (req.path.rfind("/api/", 0) == 0) {
                if (legacyRoutes) return legacyRoutes->dispatch(req);
                return tetl::HttpServer::errorResponse(503, "Legacy TETL logger is not configured (set TETL_ENCRYPTION_KEY_FILE).");
            }
            if (!staticDir.empty()) return serveStatic(staticDir, req);
            return tetl::HttpServer::errorResponse(404, "Not found. The dashboard runs on the Vite dev server (port 5173).");
        });

        std::cout << "TrustLedger X listening on http://127.0.0.1:" << port << "\n"
                  << "  platform data : " << platform.config().dataDir << "\n"
                  << "  API routes    : " << api.routeCount() << " under /api/v2\n"
                  << "  legacy TETL   : " << (legacyRoutes ? "enabled on /api" : "disabled") << "\n"
                  << "  witnesses     : " << platform.config().witnessDirs.size() << " (quorum "
                  << platform.config().witnessQuorum << ")\n"
                  << (staticDir.empty() ? "" : "  dashboard     : serving " + staticDir + "\n")
                  << "Press Ctrl+C to stop.\n"
                  << std::flush;
        server.run();
        std::cout << "\nServer stopped.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "TrustLedger X server failed to start: " << e.what() << "\n";
        return 1;
    }
}
