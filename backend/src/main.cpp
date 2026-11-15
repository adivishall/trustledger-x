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
#include "api/StaticFiles.h"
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

std::size_t envSize(const char* name, std::size_t fallback) {
    const std::string v = envOr(name, "");
    if (v.empty()) return fallback;
    const unsigned long n = std::stoul(v);
    if (n == 0 || n > 100000) throw std::runtime_error(std::string(name) + " is out of range");
    return static_cast<std::size_t>(n);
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
                     "  TLX_REQUIRE_EXISTING_KEYS=1  fail closed: never generate keys, database or witness keys\n"
                     "  TLX_STATIC_DIR          serve the built dashboard from this directory (absolute path)\n"
                     "  TLX_HTTP_WORKERS, TLX_HTTP_MAX_QUEUE, TLX_HTTP_TIMEOUT_MS, TLX_SHUTDOWN_GRACE_MS  HTTP limits\n"
                     "  TETL_PORT               port (default 8080)\n"
                     "  TLX_BIND_ADDRESS        IPv4 address to listen on (default 127.0.0.1; 0.0.0.0 only for a\n"
                     "                          hosted container behind an HTTPS proxy)\n"
                     "  TETL_CORS_ORIGIN        allowed browser origin (default http://localhost:5173)\n"
                     "  TETL_ENCRYPTION_KEY[_FILE], TETL_DB_PATH, TETL_DATA_DIR  legacy TETL logger settings\n";
        return 0;
    }
    try {
        const int port = std::stoi(envOr("TETL_PORT", "8080"));
        const std::string cors = envOr("TETL_CORS_ORIGIN", "http://localhost:5173");
        const std::string staticDir = envOr("TLX_STATIC_DIR", "");
        tetl::HttpServerOptions httpOptions;
        httpOptions.workerThreads = envSize("TLX_HTTP_WORKERS", httpOptions.workerThreads);
        httpOptions.maxQueuedConnections = envSize("TLX_HTTP_MAX_QUEUE", httpOptions.maxQueuedConnections);
        httpOptions.readTimeoutMs = static_cast<int>(envSize("TLX_HTTP_TIMEOUT_MS", 10000));
        httpOptions.writeTimeoutMs = httpOptions.readTimeoutMs;
        httpOptions.shutdownGraceMs = static_cast<int>(envSize("TLX_SHUTDOWN_GRACE_MS", 5000));

        // ---- dashboard (validated BEFORE any data is created) ------------
        std::unique_ptr<tetl::StaticFileServer> staticFiles;
        if (!staticDir.empty()) {
            staticFiles = std::make_unique<tetl::StaticFileServer>(staticDir);
        }

        // ---- TrustLedger X platform -------------------------------------
        tlx::Platform platform(tlx::PlatformConfig::fromEnvironment());
        tlx::TlxApi api(platform);
        if (staticFiles) {
            // The data directory (keys, database, credentials) must never be
            // reachable through the static root, in either direction.
            const fs::path dataCanon = fs::canonical(platform.config().dataDir);
            if (tetl::pathIsWithin(dataCanon, staticFiles->root()) || tetl::pathIsWithin(staticFiles->root(), dataCanon)) {
                throw std::runtime_error("TLX_STATIC_DIR and TLX_DATA_DIR overlap; refusing to serve the data directory");
            }
        }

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
        api.setLegacyLoggerEnabled(legacyRoutes != nullptr);

        // Loopback by default: the application is reachable from this machine
        // only. A hosted deployment (Docker/Render) opts in to another address
        // explicitly with TLX_BIND_ADDRESS and must sit behind an HTTPS proxy.
        const std::string bindAddress = envOr("TLX_BIND_ADDRESS", "127.0.0.1");
        const bool loopbackOnly = bindAddress == "127.0.0.1";
        tetl::HttpServer server(bindAddress, port, cors, [&](const tetl::HttpRequest& req) -> tetl::HttpResponse {
            if (req.path.rfind("/api/v2/", 0) == 0 || req.path == "/api/v2") return api.handle(req);
            if (req.path.rfind("/api/", 0) == 0) {
                if (legacyRoutes) return legacyRoutes->dispatch(req);
                return tetl::HttpServer::errorResponse(503, "Legacy TETL logger is not configured (set TETL_ENCRYPTION_KEY_FILE).");
            }
            if (staticFiles) return staticFiles->serve(req);
            return tetl::HttpServer::errorResponse(404, "Not found. The dashboard runs on the Vite dev server (port 5173).");
        }, httpOptions);
        server.listen();

        if (!loopbackOnly) {
            std::cout << "WARNING: listening on " << bindAddress << " (TLX_BIND_ADDRESS), not loopback only.\n"
                      << "         Expose it only behind an HTTPS proxy, and only with synthetic demo data.\n";
        }
        std::cout << "TrustLedger X listening on http://" << bindAddress << ":" << port << "\n"
                  << "  platform data : " << platform.config().dataDir << "\n"
                  << "  API routes    : " << api.routeCount() << " under /api/v2\n"
                  << "  legacy TETL   : " << (legacyRoutes ? "enabled on /api" : "disabled") << "\n"
                  << "  witnesses     : " << platform.config().witnessDirs.size() << " (quorum "
                  << platform.config().witnessQuorum << ")\n"
                  << (staticFiles ? "  dashboard     : serving " + staticFiles->root().string() + "\n" : "")
                  << "  http workers  : " << httpOptions.workerThreads << " (queue " << httpOptions.maxQueuedConnections
                  << ", timeout " << httpOptions.readTimeoutMs << " ms)\n"
                  << "Press Ctrl+C (SIGINT) or send SIGTERM to stop.\n"
                  << std::flush;
        server.run();   // returns only after every worker thread has been joined
        std::cout << "\nServer stopped: listener closed, all requests finished. Closing the database.\n" << std::flush;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "TrustLedger X server failed to start: " << e.what() << "\n";
        return 1;
    }
}
