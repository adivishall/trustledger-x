#pragma once
// ===========================================================================
// TrustLedger X — tests/tlx/TestHarness.h
//
// A tiny self-registering test framework (no external dependency, same
// philosophy as the original project's test runner). Each TLX_TEST registers
// itself through a static initializer; main() runs them all, isolates
// failures per test, and returns non-zero if anything failed.
//
//   ./tlx-tests              run everything
//   ./tlx-tests money        run tests whose name contains "money"
// ===========================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace tlxtest {

struct Registry {
    static std::vector<std::pair<std::string, std::function<void()>>>& tests() {
        static std::vector<std::pair<std::string, std::function<void()>>> t;
        return t;
    }
    static bool add(const char* name, std::function<void()> fn) {
        tests().emplace_back(name, std::move(fn));
        return true;
    }
};

struct Counters {
    static int& passed() { static int p = 0; return p; }
    static int& failed() { static int f = 0; return f; }
};

inline std::filesystem::path tempDir(const std::string& tag) {
    static int counter = 0;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("tlx_test_" + tag + "_" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
                      std::to_string(++counter));
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace tlxtest

#define TLX_TEST(name)                                                               \
    static void name();                                                              \
    static const bool name##_registered = ::tlxtest::Registry::add(#name, name);     \
    static void name()

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (cond) {                                                                  \
            ++::tlxtest::Counters::passed();                                         \
        } else {                                                                     \
            ++::tlxtest::Counters::failed();                                         \
            std::cout << "    FAIL " << __FILE__ << ":" << __LINE__ << "  " #cond "\n"; \
        }                                                                            \
    } while (0)

#define CHECK_EQ(a, b)                                                               \
    do {                                                                             \
        const auto& va_ = (a);                                                       \
        const auto& vb_ = (b);                                                       \
        if (va_ == vb_) {                                                            \
            ++::tlxtest::Counters::passed();                                         \
        } else {                                                                     \
            ++::tlxtest::Counters::failed();                                         \
            std::ostringstream os_;                                                  \
            os_ << va_ << " != " << vb_;                                             \
            std::cout << "    FAIL " << __FILE__ << ":" << __LINE__ << "  " #a " == " #b \
                      << "  (" << os_.str() << ")\n";                                \
        }                                                                            \
    } while (0)

#define CHECK_THROWS_AS(expr, Ex)                                                    \
    do {                                                                             \
        bool thrown_ = false;                                                        \
        std::string other_;                                                          \
        try {                                                                        \
            (void)(expr);                                                            \
        } catch (const Ex&) {                                                        \
            thrown_ = true;                                                          \
        } catch (const std::exception& e_) {                                         \
            other_ = e_.what();                                                      \
        } catch (...) {                                                              \
            other_ = "non-std exception";                                            \
        }                                                                            \
        if (thrown_) {                                                               \
            ++::tlxtest::Counters::passed();                                         \
        } else {                                                                     \
            ++::tlxtest::Counters::failed();                                         \
            std::cout << "    FAIL " << __FILE__ << ":" << __LINE__ << "  expected " #Ex \
                      << (other_.empty() ? " (nothing thrown)" : " got: " + other_) << "\n"; \
        }                                                                            \
    } while (0)
