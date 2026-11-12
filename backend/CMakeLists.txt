cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
project(trustledger_x LANGUAGES CXX)

# ---------------------------------------------------------------------------
# TrustLedger X (evolved from TETL). C++17 baseline is kept deliberately:
# every feature used (std::variant, std::optional, if-constexpr, structured
# bindings, SFINAE constraints) is C++17, and college lab machines still ship
# C++17 toolchains. See docs/ARCHITECTURE.md "Why not C++20".
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(TLX_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)

if(APPLE AND NOT OPENSSL_ROOT_DIR)
    foreach(prefix "/opt/homebrew/opt/openssl@3" "/usr/local/opt/openssl@3")
        if(EXISTS "${prefix}/include/openssl/evp.h")
            set(OPENSSL_ROOT_DIR "${prefix}")
            break()
        endif()
    endforeach()
endif()

find_package(OpenSSL 3.0 REQUIRED)
find_package(Threads REQUIRED)
find_package(SQLite3 QUIET)

if(NOT SQLite3_FOUND)
    foreach(prefix "/opt/homebrew/opt/sqlite" "/opt/homebrew" "/usr/local")
        if(EXISTS "${prefix}/include/sqlite3.h")
            set(SQLite3_INCLUDE_DIR "${prefix}/include")
            set(SQLite3_LIBRARY "${prefix}/lib/libsqlite3.dylib")
            if(NOT EXISTS "${SQLite3_LIBRARY}")
                set(SQLite3_LIBRARY "${prefix}/lib/libsqlite3.so")
            endif()
            set(SQLite3_FOUND TRUE)
            break()
        endif()
    endforeach()
endif()

if(NOT SQLite3_FOUND)
    message(FATAL_ERROR
        "SQLite 3 development files not found.\n"
        "  macOS:   brew install sqlite3\n"
        "  Debian:  sudo apt install libsqlite3-dev\n"
        "  Windows: vcpkg install sqlite3 (or pass -DSQLite3_LIBRARY)")
endif()

set(TLX_WARNINGS
    $<$<OR:$<CXX_COMPILER_ID:AppleClang>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:GNU>>:-Wall;-Wextra;-Wpedantic>)

function(tlx_target_defaults target)
    target_compile_options(${target} PRIVATE ${TLX_WARNINGS})
    if(TLX_SANITIZE)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Layer 0: tetl_util — dependency-free utilities + crypto primitives from the
# original project (no SQLite).
# ---------------------------------------------------------------------------
add_library(tetl_util STATIC
    src/util/Hex.cpp
    src/util/Time.cpp
    src/util/Json.cpp
    src/services/HashManager.cpp
    src/services/EncryptionManager.cpp
)
target_include_directories(tetl_util PUBLIC include src)
target_link_libraries(tetl_util PUBLIC OpenSSL::Crypto)
tlx_target_defaults(tetl_util)

# ---------------------------------------------------------------------------
# Layer 1: tlx_foundation — TrustLedger X core, crypto, domain model and the
# evidence VERIFIER. Deliberately has no SQLite/HTTP dependency so the
# independent auditor tool can link it alone.
# ---------------------------------------------------------------------------
file(GLOB TLX_FOUNDATION_SOURCES CONFIGURE_DEPENDS
    src/tlx/core/*.cpp
    src/tlx/crypto/*.cpp
    src/tlx/domain/*.cpp)
add_library(tlx_foundation STATIC ${TLX_FOUNDATION_SOURCES})
target_link_libraries(tlx_foundation PUBLIC tetl_util Threads::Threads)
tlx_target_defaults(tlx_foundation)

# ---------------------------------------------------------------------------
# Layer 2a: tetl_core — the ORIGINAL TETL logger (preserved, still served on
# /api/* for backward compatibility).
# ---------------------------------------------------------------------------
add_library(tetl_core STATIC
    src/models/Transaction.cpp
    src/models/ChainRecord.cpp
    src/repositories/Database.cpp
    src/repositories/TransactionRepository.cpp
    src/repositories/AuditRepository.cpp
    src/services/TransactionService.cpp
    src/services/IntegrityService.cpp
    src/services/AnalyticsService.cpp
    src/services/LegacyImporter.cpp
    src/api/HttpServer.cpp
    src/api/StaticFiles.cpp
    src/api/ApiRoutes.cpp
)
target_link_libraries(tetl_core PUBLIC tetl_util Threads::Threads)
if(SQLite3_LIBRARY)
    target_include_directories(tetl_core PUBLIC ${SQLite3_INCLUDE_DIR})
    target_link_libraries(tetl_core PUBLIC ${SQLite3_LIBRARY})
else()
    target_link_libraries(tetl_core PUBLIC SQLite::SQLite3)
endif()
tlx_target_defaults(tetl_core)

# ---------------------------------------------------------------------------
# Layer 2b: tlx_platform — storage, services, HTTP routes of TrustLedger X.
# ---------------------------------------------------------------------------
file(GLOB TLX_PLATFORM_SOURCES CONFIGURE_DEPENDS
    src/tlx/storage/*.cpp
    src/tlx/services/*.cpp
    src/tlx/api/*.cpp)
add_library(tlx_platform STATIC ${TLX_PLATFORM_SOURCES})
target_link_libraries(tlx_platform PUBLIC tlx_foundation tetl_core)
tlx_target_defaults(tlx_platform)

# ---------------------------------------------------------------------------
# Executables
# ---------------------------------------------------------------------------
add_executable(tetl-server src/main.cpp)
target_link_libraries(tetl-server PRIVATE tlx_platform)
tlx_target_defaults(tetl-server)

add_executable(tetl src/tools/tetl_cli.cpp)
target_link_libraries(tetl PRIVATE tetl_core)
tlx_target_defaults(tetl)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/tlx_cli.cpp")
    add_executable(tlx tools/tlx_cli.cpp)
    target_link_libraries(tlx PRIVATE tlx_platform)
    tlx_target_defaults(tlx)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/tlx_verify.cpp")
    # Independent auditor tool: links ONLY tlx_foundation (no SQLite, no server).
    add_executable(tlx-verify tools/tlx_verify.cpp)
    target_link_libraries(tlx-verify PRIVATE tlx_foundation)
    tlx_target_defaults(tlx-verify)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/tlx_bench.cpp")
    add_executable(tlx-bench tools/tlx_bench.cpp)
    target_link_libraries(tlx-bench PRIVATE tlx_platform)
    tlx_target_defaults(tlx-bench)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
add_executable(tetl-tests tests/test_main.cpp)
target_link_libraries(tetl-tests PRIVATE tetl_core)
tlx_target_defaults(tetl-tests)
add_test(NAME legacy-backend-tests COMMAND tetl-tests)

file(GLOB TLX_TEST_SOURCES CONFIGURE_DEPENDS tests/tlx/*.cpp)
if(TLX_TEST_SOURCES)
    add_executable(tlx-tests ${TLX_TEST_SOURCES})
    target_include_directories(tlx-tests PRIVATE tests)
    target_link_libraries(tlx-tests PRIVATE tlx_platform)
    tlx_target_defaults(tlx-tests)
    if(TARGET tlx)
        # Hosting tests drive the real CLI (seed-demo --public-demo) in temp dirs.
        add_dependencies(tlx-tests tlx)
        target_compile_definitions(tlx-tests PRIVATE TLX_CLI_PATH="$<TARGET_FILE:tlx>")
    endif()
    add_test(NAME tlx-tests COMMAND tlx-tests)
endif()
