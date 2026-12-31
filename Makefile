BIN := addons/godot_mcp/bin
TARGET ?= linux
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic
PYTHON ?= python3
ifeq ($(TARGET),windows)
BRIDGE := $(BIN)/bridge.dll
BRIDGE_FLAGS := -static -s
BRIDGE_LIBS := -lws2_32 -lbcrypt
TEST_FLAGS := -static -s
TEST_BIN := native_test.exe
else ifeq ($(TARGET),linux)
BRIDGE := $(BIN)/bridge.so
BRIDGE_FLAGS := -fPIC -fvisibility=hidden -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -s -pthread
BRIDGE_LIBS :=
TEST_FLAGS := -pthread
TEST_BIN := native_test
else
$(error Supported targets are linux and windows)
endif

.PHONY: all test unit-test package clean
all: $(BRIDGE)

$(BRIDGE): native/*.cpp native/*.h
	mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $(BRIDGE_FLAGS) -shared native/*.cpp -o $@.new $(BRIDGE_LIBS)
	mv $@.new $@

unit-test: native/*.h tests/native_test.cpp
	$(CXX) $(CXXFLAGS) $(TEST_FLAGS) tests/native_test.cpp -o $(TEST_BIN) $(BRIDGE_LIBS)
	./$(TEST_BIN)

test: all unit-test
	$(PYTHON) tests/integration.py

package: test
	$(PYTHON) tests/package.py

clean:
	rm -f $(BRIDGE) $(TEST_BIN)
