// TrustLedger X — tests/tlx/main.cpp : runner for all TLX_TEST cases.
#include "TestHarness.h"

#include <cstring>
#include <exception>

int main(int argc, char** argv) {
    {
        std::error_code ec;
        const auto abs = std::filesystem::absolute(argv[0], ec);
        tlxtest::selfPath() = ec ? std::string(argv[0]) : abs.string();
    }
    if (argc >= 3 && std::strcmp(argv[1], "--child") == 0) {
        const auto it = tlxtest::ChildModes::modes().find(argv[2]);
        if (it == tlxtest::ChildModes::modes().end()) return 70;
        return it->second(argc - 3, argv + 3);
    }
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int testsRun = 0, testsFailed = 0;
    const auto start = std::chrono::steady_clock::now();
    for (const auto& [name, fn] : tlxtest::Registry::tests()) {
        if (filter && std::strstr(name.c_str(), filter) == nullptr) continue;
        ++testsRun;
        const int failedBefore = tlxtest::Counters::failed();
        std::cout << "== " << name << "\n" << std::flush;
        try {
            fn();
        } catch (const std::exception& e) {
            ++tlxtest::Counters::failed();
            std::cout << "    FAIL uncaught exception: " << e.what() << "\n";
        } catch (...) {
            ++tlxtest::Counters::failed();
            std::cout << "    FAIL uncaught non-std exception\n";
        }
        if (tlxtest::Counters::failed() != failedBefore) ++testsFailed;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    std::cout << "\n" << testsRun << " tests, " << tlxtest::Counters::passed() << " checks passed, "
              << tlxtest::Counters::failed() << " checks failed, " << testsFailed << " tests failed (" << ms
              << " ms)\n";
    return tlxtest::Counters::failed() == 0 && testsRun > 0 ? 0 : 1;
}
