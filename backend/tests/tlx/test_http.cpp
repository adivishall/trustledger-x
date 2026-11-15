// TrustLedger X — tests/tlx/test_http.cpp
//
// Regression tests for the hosting preflight findings:
//   B1  static-file path containment (absolute paths, encodings, traversal,
//       symlink escapes, non-regular files) — unit level AND through a real
//       HttpServer on an ephemeral loopback port;
//   B3  HTTP server lifecycle: SIGINT/SIGTERM in a separate process without an
//       extra request, in-flight requests finishing, refusal of new
//       connections during shutdown, worker joining, overload 503, read
//       timeouts, concurrency without deadlock, repeated start/stop, and a
//       platform-backed shutdown (no database use after run() returns).
// Only synthetic files in temporary directories are used.
#include "TestHarness.h"
#include "TestProcess.h"

#include "api/HttpServer.h"
#include "api/StaticFiles.h"
#include "tlx/api/TlxApi.h"
#include "tlx/services/Platform.h"

#include <sys/stat.h>

#include <atomic>
#include <condition_variable>
#include <csignal>
#include <fstream>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;
using namespace tlxtest;

namespace {

const char* kSecretMarker = "SYNTHETIC-SECRET-FIXTURE-0123456789";

void writeFile(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << content;
}

std::string encodeSpaces(const std::string& s) {
    std::string out;
    for (char c : s) out += (c == ' ') ? std::string("%20") : std::string(1, c);
    return out;
}

// A static root with a normal Vite-like layout plus an "outside" tree holding
// a fake key at the same relative location the real hosting key would have.
struct StaticFixture {
    fs::path base;
    fs::path root;
    fs::path outside;
    fs::path fakeOrgKey;
    StaticFixture() : base(tempDir("static")) {
        base = fs::canonical(base);
        root = base / "dist";
        outside = base / "outside";
        writeFile(root / "index.html", "<html>INDEX</html>");
        writeFile(root / "assets" / "app.js", "console.log('app')");
        writeFile(root / "assets" / "nested" / "deep" / "chunk.css", "body{}");
        writeFile(root / "keys" / "org.key", kSecretMarker);            // forbidden name INSIDE the root
        writeFile(root / "demo-credentials.txt", kSecretMarker);
        writeFile(root / ".env", kSecretMarker);
        writeFile(outside / "secret.txt", kSecretMarker);
        fakeOrgKey = base / "Users" / "someone" / "Library" / "Application Support" / "TrustLedgerX" / "production-demo" /
                     "keys" / "org.key";
        writeFile(fakeOrgKey, kSecretMarker);
        fs::create_symlink(outside / "secret.txt", root / "assets" / "leak.txt");   // file symlink escape
        fs::create_symlink(outside, root / "linkdir");                              // directory symlink escape
        fs::create_symlink(root / "assets" / "app.js", root / "alias.js");          // symlink staying inside
        ::mkfifo((root / "assets" / "pipe.js").c_str(), 0600);                      // non-regular file
    }
};

tetl::HttpRequest get(const std::string& path) {
    tetl::HttpRequest r;
    r.method = "GET";
    r.path = path;
    return r;
}

bool denied(const tetl::HttpResponse& r) {
    return r.status == 404 && r.body.find(kSecretMarker) == std::string::npos && r.body.find('/') == std::string::npos;
}

// Runs an HttpServer on an ephemeral port in a background thread.
struct RunningServer {
    std::unique_ptr<tetl::HttpServer> server;
    std::thread thread;
    int port{0};
    RunningServer(tetl::HttpServer::Handler h, tetl::HttpServerOptions o = {}) {
        o.installSignalHandlers = false;
        server = std::make_unique<tetl::HttpServer>("127.0.0.1", 0, "", std::move(h), o);
        server->listen();
        port = server->port();
        thread = std::thread([this] { server->run(); });
    }
    // Returns milliseconds until run() returned.
    long long stop() {
        const auto t0 = std::chrono::steady_clock::now();
        server->requestStop();
        if (thread.joinable()) thread.join();
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    }
    ~RunningServer() {
        if (thread.joinable()) stop();
    }
};

struct Latch {
    std::mutex m;
    std::condition_variable cv;
    bool open{false};
    void release() {
        { std::lock_guard<std::mutex> l(m); open = true; }
        cv.notify_all();
    }
    void wait() {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [&] { return open; });
    }
};

bool waitFor(const std::function<bool()>& pred, int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

} // namespace

// ===========================================================================
// B1 — static files
// ===========================================================================
TLX_TEST(static_files_serve_assets_and_spa_routes) {
    StaticFixture f;
    tetl::StaticFileServer s(f.root.string());
    auto r = s.serve(get("/"));
    CHECK_EQ(r.status, 200);
    CHECK_EQ(r.body, std::string("<html>INDEX</html>"));
    CHECK(r.contentType.find("text/html") == 0);
    CHECK_EQ(s.serve(get("/index.html")).body, std::string("<html>INDEX</html>"));
    r = s.serve(get("/assets/app.js"));
    CHECK_EQ(r.status, 200);
    CHECK_EQ(r.body, std::string("console.log('app')"));
    CHECK(r.contentType.find("text/javascript") == 0);
    r = s.serve(get("/assets/nested/deep/chunk.css"));
    CHECK_EQ(r.status, 200);
    CHECK(r.contentType.find("text/css") == 0);
    // React route fallback (extension-less, not on disk) -> index.html.
    CHECK_EQ(s.serve(get("/transactions/TXN-1234")).body, std::string("<html>INDEX</html>"));
    CHECK_EQ(s.serve(get("/approvals/")).body, std::string("<html>INDEX</html>"));
    // A missing file WITH an extension is a 404, not HTML.
    CHECK_EQ(s.serve(get("/assets/missing.js")).status, 404);
    // A symlink that stays inside the root is fine.
    CHECK_EQ(s.serve(get("/alias.js")).body, std::string("console.log('app')"));
    // Only GET.
    tetl::HttpRequest post = get("/index.html");
    post.method = "POST";
    CHECK_EQ(s.serve(post).status, 404);
}

TLX_TEST(static_files_refuse_absolute_and_traversal_paths) {
    StaticFixture f;
    tetl::StaticFileServer s(f.root.string());
    // The original B1 exploit: "//etc/passwd" made path(root) / "/etc/passwd" == "/etc/passwd".
    CHECK(denied(s.serve(get("//etc/hosts"))));
    CHECK(denied(s.serve(get("//etc/passwd"))));
    CHECK(denied(s.serve(get("/" + f.fakeOrgKey.string()))));                 // "//Users/.../keys/org.key"
    CHECK(denied(s.serve(get("/" + (f.outside / "secret.txt").string()))));
    CHECK(denied(s.serve(get("/../outside/secret.txt"))));
    CHECK(denied(s.serve(get("/assets/../../outside/secret.txt"))));
    CHECK(denied(s.serve(get("/assets/./app.js"))));
    CHECK(denied(s.serve(get("/assets//app.js"))));
    CHECK(denied(s.serve(get("/..\\..\\outside\\secret.txt"))));
    CHECK(denied(s.serve(get(std::string("/index.html\0.js", 15)))));          // embedded NUL
    CHECK(denied(s.serve(get("/assets/app\x01.js"))));                          // control byte
    CHECK(denied(s.serve(get("/" + std::string(1100, 'a')))));                  // over-long
    CHECK(denied(s.serve(get(""))));                                            // not starting with '/'
    CHECK(denied(s.serve(get("index.html"))));
    // Secret-looking names are never served, even from inside the root.
    CHECK(denied(s.serve(get("/keys/org.key"))));
    CHECK(denied(s.serve(get("/demo-credentials.txt"))));
    CHECK(denied(s.serve(get("/.env"))));
    CHECK(denied(s.serve(get("/production.sqlite"))));
    CHECK(!s.resolve("//etc/hosts").has_value());
}

TLX_TEST(static_files_refuse_symlink_escapes_and_special_files) {
    StaticFixture f;
    tetl::StaticFileServer s(f.root.string());
    CHECK(denied(s.serve(get("/assets/leak.txt"))));        // symlink -> outside file
    CHECK(denied(s.serve(get("/linkdir/secret.txt"))));     // through a symlinked directory
    CHECK(denied(s.serve(get("/assets"))));                 // directory
    CHECK(denied(s.serve(get("/assets/nested"))));          // directory, extension-less
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(denied(s.serve(get("/assets/pipe.js"))));         // FIFO: refused, and must not block
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));
    CHECK(!tetl::pathIsWithin("/srv/app", "/srv/ap"));        // component-wise, not string prefix
    CHECK(tetl::pathIsWithin("/srv/ap/x", "/srv/ap"));
    CHECK(tetl::pathIsWithin("/srv/ap", "/srv/ap"));
    CHECK(!tetl::pathIsWithin("/srv", "/srv/ap"));
    bool threw = false;
    try {
        tetl::StaticFileServer bad((f.base / "does-not-exist").string());
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
}

TLX_TEST(static_files_end_to_end_through_http_server) {
    StaticFixture f;
    tetl::StaticFileServer s(f.root.string());
    RunningServer rs([&](const tetl::HttpRequest& req) {
        if (req.path.rfind("/api/", 0) == 0) return tetl::HttpServer::jsonResponse(200, "{\"ok\":true}");
        return s.serve(req);
    });
    const auto ok = httpGet(rs.port, "/assets/app.js");
    CHECK_EQ(ok.status, 200);
    CHECK_EQ(ok.body, std::string("console.log('app')"));
    CHECK(ok.head.find("X-Content-Type-Options: nosniff") != std::string::npos);

    const std::string fakeKeyTarget = "/" + encodeSpaces(f.fakeOrgKey.string());
    const std::vector<std::string> attacks = {
        "//etc/hosts",
        "//etc/passwd",
        fakeKeyTarget,                                  // //<tmp>/Users/someone/Library/Application%20Support/.../org.key
        "/%2Fetc%2Fhosts",                              // encoded absolute path
        "/%2f%2fetc/passwd",
        "/%2e%2e/%2e%2e/%2e%2e/etc/hosts",              // encoded traversal
        "/assets/..%2F..%2Foutside/secret.txt",         // mixed encoding
        "/assets/%2E%2E/%2E%2E/outside/secret.txt",
        "/..%5C..%5Coutside%5Csecret.txt",              // encoded backslashes
        "/assets/leak.txt",                             // symlink escape
        "/linkdir/secret.txt",
        "/keys/org.key",
        "/%6beys/org.key",                              // encoded forbidden name
    };
    for (const auto& target : attacks) {
        const auto r = httpGet(rs.port, target);
        CHECK(r.status == 404 || r.status == 400);
        CHECK(r.body.find(kSecretMarker) == std::string::npos);
        if (r.body.find(kSecretMarker) != std::string::npos) std::cout << "    leaked via " << target << "\n";
    }
    // Malformed requests are rejected by the server before any file lookup.
    CHECK_EQ(httpGet(rs.port, "/index.html%00.js").status, 400);   // NUL after decoding
    CHECK_EQ(httpGet(rs.port, "/bad%zzescape").status, 400);
    CHECK_EQ(rawRequest(rs.port, "GET http://127.0.0.1/etc/hosts HTTP/1.1\r\n\r\n").status, 400);   // absolute-form
    CHECK_EQ(rawRequest(rs.port, "GARBAGE\r\n\r\n").status, 400);
    CHECK_EQ(rawRequest(rs.port, "POST /api/x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n").status, 501);
    CHECK(rs.stop() < 3000);
}

// ===========================================================================
// B3 — server lifecycle
// ===========================================================================
TLX_TEST(http_server_stops_promptly_without_extra_request) {
    RunningServer rs([](const tetl::HttpRequest&) { return tetl::HttpServer::jsonResponse(200, "{}"); });
    CHECK_EQ(httpGet(rs.port, "/x").status, 200);
    const int port = rs.port;
    const auto ms = rs.stop();
    CHECK(ms < 1000);
    CHECK_EQ(rs.server->activeConnections(), std::size_t{0});
    CHECK(connectLocal(port) < 0);   // listener closed: connection refused
}

TLX_TEST(http_server_finishes_inflight_request_and_refuses_new_connections) {
    Latch latch;
    std::atomic<int> inHandler{0};
    std::atomic<int> handled{0};
    tetl::HttpServerOptions o;
    o.shutdownGraceMs = 5000;
    RunningServer rs(
        [&](const tetl::HttpRequest& req) {
            ++inHandler;
            if (req.path == "/slow") latch.wait();
            ++handled;
            --inHandler;
            return tetl::HttpServer::jsonResponse(200, "{\"done\":true}");
        },
        o);
    RawResponse slow;
    std::thread client([&] { slow = httpGet(rs.port, "/slow", 10000); });
    CHECK(waitFor([&] { return inHandler.load() == 1; }, 3000));

    std::thread stopper([&] { rs.server->requestStop(); });
    // New connections are refused once shutdown begins.
    CHECK(waitFor([&] {
        const int fd = connectLocal(rs.port);
        if (fd >= 0) ::close(fd);
        return fd < 0;
    }, 3000));
    CHECK_EQ(rs.server->activeConnections(), std::size_t{1});   // still waiting for the in-flight request
    latch.release();
    stopper.join();
    client.join();
    rs.thread.join();   // run() returned
    CHECK_EQ(slow.status, 200);
    CHECK_EQ(slow.body, std::string("{\"done\":true}"));
    CHECK_EQ(inHandler.load(), 0);
    CHECK_EQ(rs.server->activeConnections(), std::size_t{0});
    const int after = handled.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK_EQ(handled.load(), after);   // nothing runs after run() returned
}

TLX_TEST(http_server_grace_period_unblocks_stalled_clients) {
    std::atomic<int> calls{0};
    tetl::HttpServerOptions o;
    o.shutdownGraceMs = 200;
    o.readTimeoutMs = 20000;   // the stalled client would otherwise hold the worker for 20 s
    RunningServer rs([&](const tetl::HttpRequest&) { ++calls; return tetl::HttpServer::jsonResponse(200, "{}"); }, o);
    const int fd = connectLocal(rs.port);
    CHECK(fd >= 0);
    sendRaw(fd, "GET /partial HTTP/1.1\r\nHost: x\r\n");   // headers never finished
    CHECK(waitFor([&] { return rs.server->activeConnections() == 1; }, 3000));
    const auto ms = rs.stop();
    CHECK(ms < 2000);
    CHECK_EQ(calls.load(), 0);
    CHECK_EQ(rs.server->activeConnections(), std::size_t{0});
    ::close(fd);
}

TLX_TEST(http_server_overload_returns_503_with_retry_after) {
    Latch latch;
    std::atomic<int> inHandler{0};
    tetl::HttpServerOptions o;
    o.workerThreads = 1;
    o.maxQueuedConnections = 1;
    RunningServer rs(
        [&](const tetl::HttpRequest&) {
            ++inHandler;
            latch.wait();
            --inHandler;
            return tetl::HttpServer::jsonResponse(200, "{}");
        },
        o);
    RawResponse a, b;
    std::thread ta([&] { a = httpGet(rs.port, "/a", 10000); });
    CHECK(waitFor([&] { return inHandler.load() == 1; }, 3000));
    std::thread tb([&] { b = httpGet(rs.port, "/b", 10000); });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));   // b is queued
    const auto c = httpGet(rs.port, "/c", 5000);                    // queue full -> 503
    CHECK_EQ(c.status, 503);
    CHECK(c.head.find("Retry-After: 1") != std::string::npos);
    CHECK(rs.server->rejectedConnections() >= 1);
    latch.release();
    ta.join();
    tb.join();
    CHECK_EQ(a.status, 200);
    CHECK_EQ(b.status, 200);
}

TLX_TEST(http_server_read_timeout_frees_the_worker) {
    tetl::HttpServerOptions o;
    o.workerThreads = 1;
    o.readTimeoutMs = 300;
    RunningServer rs([](const tetl::HttpRequest&) { return tetl::HttpServer::jsonResponse(200, "{}"); }, o);
    const int fd = connectLocal(rs.port);
    CHECK(fd >= 0);
    const auto t0 = std::chrono::steady_clock::now();
    const auto idle = parseRaw(readAll(fd, 3000));   // send nothing at all
    ::close(fd);
    CHECK_EQ(idle.status, 408);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));
    CHECK_EQ(httpGet(rs.port, "/after").status, 200);   // the single worker is free again
    // Slowloris: one byte at a time never completes inside the deadline.
    const int slow = connectLocal(rs.port);
    std::thread drip([slow] {
        for (int i = 0; i < 10; ++i) {
            if (!sendRaw(slow, "G")) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
    const auto t1 = std::chrono::steady_clock::now();
    const auto dripped = parseRaw(readAll(slow, 3000));
    const auto dripMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
    drip.join();
    ::close(slow);
    // The server answers 408 and closes at the whole-request deadline. (If the
    // client was still sending, the kernel may turn the close into a reset
    // and drop the 408 text, so either outcome counts — what matters is that
    // the connection ended near the deadline, not after all 10 bytes.)
    CHECK(dripped.status == 408 || dripped.status == 0);
    CHECK(dripMs < 900);
    CHECK_EQ(httpGet(rs.port, "/after-drip").status, 200);
}

TLX_TEST(http_server_concurrent_requests_do_not_deadlock) {
    std::mutex platformLike;   // the API serialises on one mutex, like TlxApi
    std::atomic<int> handled{0};
    tetl::HttpServerOptions o;
    o.workerThreads = 8;
    o.maxQueuedConnections = 256;
    RunningServer rs(
        [&](const tetl::HttpRequest&) {
            std::lock_guard<std::mutex> l(platformLike);
            ++handled;
            return tetl::HttpServer::jsonResponse(200, "{}");
        },
        o);
    std::atomic<int> okCount{0};
    std::vector<std::thread> clients;
    for (int t = 0; t < 32; ++t) {
        clients.emplace_back([&] {
            for (int i = 0; i < 5; ++i) {
                if (httpGet(rs.port, "/c", 10000).status == 200) ++okCount;
            }
        });
    }
    for (auto& c : clients) c.join();
    CHECK_EQ(okCount.load(), 160);
    CHECK_EQ(handled.load(), 160);
    CHECK(rs.stop() < 2000);
}

TLX_TEST(http_server_repeated_start_stop_cycles) {
    for (int i = 0; i < 5; ++i) {
        RunningServer rs([](const tetl::HttpRequest&) { return tetl::HttpServer::jsonResponse(200, "{}"); });
        CHECK_EQ(httpGet(rs.port, "/").status, 200);
        CHECK(rs.stop() < 1000);
    }
    // The same object can run again after a stop.
    tetl::HttpServerOptions o;
    o.installSignalHandlers = false;
    tetl::HttpServer server("127.0.0.1", 0, "", [](const tetl::HttpRequest&) { return tetl::HttpServer::jsonResponse(200, "{}"); }, o);
    for (int i = 0; i < 2; ++i) {
        server.listen();
        const int port = server.port();
        std::thread t([&] { server.run(); });
        CHECK_EQ(httpGet(port, "/").status, 200);
        server.requestStop();
        t.join();
    }
}

TLX_TEST(http_server_restores_signal_dispositions) {
    struct sigaction before {};
    ::sigaction(SIGTERM, nullptr, &before);
    tetl::HttpServerOptions o;
    o.installSignalHandlers = true;
    tetl::HttpServer server("127.0.0.1", 0, "", [](const tetl::HttpRequest&) { return tetl::HttpServer::jsonResponse(200, "{}"); }, o);
    server.listen();
    std::thread t([&] { server.run(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    struct sigaction during {};
    ::sigaction(SIGTERM, nullptr, &during);
    server.requestStop();
    t.join();
    struct sigaction after {};
    ::sigaction(SIGTERM, nullptr, &after);
    CHECK(during.sa_handler != before.sa_handler);
    CHECK(after.sa_handler == before.sa_handler);
}

// ---- signal handling in a separate process -----------------------------------
// Child: serves on an ephemeral port with signal handling enabled, prints the
// port, and reports after run() returns. "/slow" takes 400 ms.
TLX_CHILD_MODE(http_signal_child) {
    (void)argc;
    (void)argv;
    std::atomic<int> inHandler{0};
    tetl::HttpServerOptions o;
    o.installSignalHandlers = true;
    tetl::HttpServer server("127.0.0.1", 0, "", [&](const tetl::HttpRequest& req) {
        ++inHandler;
        if (req.path == "/slow") std::this_thread::sleep_for(std::chrono::milliseconds(400));
        --inHandler;
        return tetl::HttpServer::jsonResponse(200, "{\"done\":true}");
    }, o);
    server.listen();
    std::cout << "PORT " << server.port() << std::endl;
    server.run();
    std::cout << "STOPPED active=" << server.activeConnections() << " inHandler=" << inHandler.load() << std::endl;
    return 0;
}

// Child: like http_signal_child, but it waits 500 ms between listen() and
// run() — the window in which main.cpp prints its banner. A signal arriving
// there must still lead to a clean exit (regression: handlers used to be
// installed only by run(), so the default action killed the process).
TLX_CHILD_MODE(http_signal_early_child) {
    (void)argc;
    (void)argv;
    tetl::HttpServerOptions o;
    o.installSignalHandlers = true;
    tetl::HttpServer server("127.0.0.1", 0, "", [](const tetl::HttpRequest&) {
        return tetl::HttpServer::jsonResponse(200, "{}");
    }, o);
    server.listen();
    std::cout << "PORT " << server.port() << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    server.run();
    std::cout << "STOPPED active=" << server.activeConnections() << " inHandler=0" << std::endl;
    return 0;
}

// Child: the real composition (Platform + TlxApi + HttpServer) on a temporary
// data directory, like main.cpp. After run() returns it checks that no API
// call is still executing, then destroys the API and the Platform (database).
TLX_CHILD_MODE(platform_signal_child) {
    if (argc < 1) return 64;
    tlx::PlatformConfig c;
    c.dataDir = argv[0];
    c.autoCheckpointEvery = 0;
    std::atomic<int> inApi{0};
    std::atomic<int> afterStop{0};
    std::atomic<bool> stopped{false};
    {
        tlx::Platform platform(c);
        tlx::TlxApi api(platform);
        tetl::HttpServerOptions o;
        o.installSignalHandlers = true;
        tetl::HttpServer server("127.0.0.1", 0, "", [&](const tetl::HttpRequest& req) {
            ++inApi;
            if (stopped.load()) ++afterStop;
            if (req.path == "/slow-health") std::this_thread::sleep_for(std::chrono::milliseconds(300));
            auto res = api.handle(tetl::HttpRequest{req.method, "/api/v2/health", {}, {}, ""});
            --inApi;
            return res;
        }, o);
        server.listen();
        std::cout << "PORT " << server.port() << std::endl;
        server.run();
        stopped = true;
        std::cout << "STOPPED inApi=" << inApi.load() << std::endl;
    }   // api and platform (database, scheduler thread) destroyed here
    std::cout << "CLEAN afterStop=" << afterStop.load() << std::endl;
    return 0;
}

namespace {
struct SignalRun {
    std::string output;
    bool exited{false};
    int status{0};
    int port{0};
};

Child startChild(const std::vector<std::string>& extra, int& port) {
    std::vector<std::string> argv = {selfPath(), "--child"};
    argv.insert(argv.end(), extra.begin(), extra.end());
    Child ch = spawnProcess(argv);
    const std::string line = readLine(ch.outFd, 10000);
    port = line.rfind("PORT ", 0) == 0 ? std::atoi(line.c_str() + 5) : 0;
    return ch;
}
} // namespace

TLX_TEST(http_server_exits_on_sigterm_and_sigint_without_a_request) {
    for (int sig : {SIGTERM, SIGINT}) {
        int port = 0;
        Child ch = startChild({"http_signal_child"}, port);
        CHECK(ch.pid > 0);
        CHECK(port > 0);
        if (ch.pid <= 0 || port <= 0) {
            if (ch.pid > 0) killAndReap(ch.pid);
            continue;
        }
        const auto t0 = std::chrono::steady_clock::now();
        ::kill(ch.pid, sig);   // no HTTP request follows
        int status = 0;
        const bool exited = waitExit(ch.pid, 3000, status);
        CHECK(exited);
        if (!exited) {
            killAndReap(ch.pid);
            continue;
        }
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        const std::string out = readAll(ch.outFd, 1000);
        CHECK(out.find("STOPPED active=0 inHandler=0") != std::string::npos);
        ::close(ch.outFd);
        CHECK(connectLocal(port) < 0);   // port closed
    }
}

TLX_TEST(http_server_signal_between_listen_and_run_exits_cleanly) {
    for (int sig : {SIGTERM, SIGINT}) {
        int port = 0;
        Child ch = startChild({"http_signal_early_child"}, port);
        CHECK(port > 0);
        if (port <= 0) {
            if (ch.pid > 0) killAndReap(ch.pid);
            continue;
        }
        ::kill(ch.pid, sig);   // lands before run() starts
        int status = 0;
        const bool exited = waitExit(ch.pid, 5000, status);
        CHECK(exited);
        if (!exited) {
            killAndReap(ch.pid);
            continue;
        }
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);   // not killed by the signal
        const std::string out = readAll(ch.outFd, 1000);
        CHECK(out.find("STOPPED active=0") != std::string::npos);
        ::close(ch.outFd);
    }
}

TLX_TEST(http_server_sigterm_lets_active_request_finish) {
    int port = 0;
    Child ch = startChild({"http_signal_child"}, port);
    CHECK(port > 0);
    if (port <= 0) {
        if (ch.pid > 0) killAndReap(ch.pid);
        return;
    }
    RawResponse slow;
    std::thread client([&] { slow = httpGet(port, "/slow", 5000); });
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    ::kill(ch.pid, SIGTERM);
    client.join();
    int status = 0;
    const bool exited = waitExit(ch.pid, 5000, status);
    CHECK(exited);
    if (!exited) killAndReap(ch.pid);
    CHECK_EQ(slow.status, 200);
    CHECK_EQ(slow.body, std::string("{\"done\":true}"));
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    const std::string out = readAll(ch.outFd, 1000);
    CHECK(out.find("STOPPED active=0 inHandler=0") != std::string::npos);
    ::close(ch.outFd);
}

TLX_TEST(platform_shutdown_on_sigterm_closes_database_after_last_request) {
    const auto dir = tempDir("sigplat") / "data";
    int port = 0;
    Child ch = startChild({"platform_signal_child", dir.string()}, port);
    CHECK(port > 0);
    if (port <= 0) {
        if (ch.pid > 0) killAndReap(ch.pid);
        return;
    }
    CHECK_EQ(httpGet(port, "/health").status, 200);
    RawResponse slow;
    std::thread client([&] { slow = httpGet(port, "/slow-health", 5000); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ::kill(ch.pid, SIGTERM);
    client.join();
    int status = 0;
    const bool exited = waitExit(ch.pid, 8000, status);
    CHECK(exited);
    if (!exited) killAndReap(ch.pid);
    CHECK_EQ(slow.status, 200);
    CHECK(slow.body.find("\"status\":\"ok\"") != std::string::npos);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    const std::string out = readAll(ch.outFd, 1000);
    CHECK(out.find("STOPPED inApi=0") != std::string::npos);
    CHECK(out.find("CLEAN afterStop=0") != std::string::npos);
    ::close(ch.outFd);
    // A clean SQLite close checkpoints and removes the WAL.
    CHECK(!fs::exists(dir / "trustledger.sqlite-wal") || fs::file_size(dir / "trustledger.sqlite-wal") == 0);
}
