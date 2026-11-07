# TETL — plain Makefile fallback for machines without CMake.
# Produces the same binaries as the CMake build:
#   build/tetl-server  build/tetl  build/tetl-tests
#
# macOS (Homebrew OpenSSL + SDK sqlite3):
#   make
# Any tweaks: pass CXX/LDFLAGS on the command line, e.g.
#   make CXXFLAGS=-I/opt/homebrew/include LDFLAGS="-L/opt/homebrew/lib -lssl -lcrypto"

CXX      ?= c++
CXXFLAGS += -std=c++17 -Wall -Wextra -Wpedantic -Iinclude -Isrc
LDFLAGS  += -lssl -lcrypto -lsqlite3 -lpthread

# macOS: brew openssl headers
BREW_SSL := $(shell test -d /opt/homebrew/opt/openssl/include && echo /opt/homebrew/opt/openssl/include)
ifneq ($(BREW_SSL),)
CXXFLAGS += -I$(BREW_SSL)
LDFLAGS  += -L/opt/homebrew/opt/openssl/lib
endif
# macOS: sqlite3 headers inside CommandLineTools SDK
SDK_SQLITE := /Library/Developer/CommandLineTools/SDKs/MacOSX.sdk/usr/include
export CXXFLAGS SDK_SQLITE

SRCS := $(wildcard src/util/*.cpp src/models/*.cpp src/services/*.cpp \
                    src/repositories/*.cpp src/api/*.cpp)
OBJS := $(patsubst src/%.cpp,build/obj/%.o,$(SRCS))

BIN := build/tetl-tests build/tetl-server build/tetl

.PHONY: all test clean

all: $(BIN)

build/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -Itests -c $< -o $@

build/bin/tetl_core.a: $(OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

build/tetl-tests: tests/test_main.cpp build/bin/tetl_core.a
	$(CXX) $(CXXFLAGS) -MMD -MP -c tests/test_main.cpp -o build/obj/tests_main.o
	$(CXX) build/obj/tests_main.o build/bin/tetl_core.a $(LDFLAGS) -o $@

build/tetl-server: src/main.cpp build/bin/tetl_core.a
	$(CXX) $(CXXFLAGS) -MMD -MP -c src/main.cpp -o build/obj/server_main.o
	$(CXX) build/obj/server_main.o build/bin/tetl_core.a $(LDFLAGS) -o $@

build/tetl: src/tools/tetl_cli.cpp build/bin/tetl_core.a
	$(CXX) $(CXXFLAGS) -MMD -MP -c src/tools/tetl_cli.cpp -o build/obj/cli.o
	$(CXX) build/obj/cli.o build/bin/tetl_core.a $(LDFLAGS) -o $@

test: build/tetl-tests
	./build/tetl-tests

clean:
	rm -rf build

-include $(OBJS:.o=.d) build/obj/tests_main.d build/obj/server_main.d build/obj/cli.d
