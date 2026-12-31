BIN := addons/godot_mcp/bin
TARGET ?= $(shell go env GOOS)
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic
PYTHON ?= python3
ifeq ($(TARGET),windows)
SERVER := $(BIN)/godot-mcp.exe
BRIDGE := $(BIN)/bridge.dll
BRIDGE_FLAGS := -static -s
else ifeq ($(TARGET),linux)
SERVER := $(BIN)/godot-mcp
BRIDGE := $(BIN)/bridge.so
BRIDGE_FLAGS := -fPIC -fvisibility=hidden
else
$(error Supported targets are linux and windows)
endif

.PHONY: all test package clean
all: $(SERVER) $(BRIDGE)

$(SERVER): server/*.go go.mod go.sum
	mkdir -p $(BIN)
	CGO_ENABLED=0 GOOS=$(TARGET) GOARCH=amd64 go build -buildvcs=false -trimpath -ldflags="-s -w" -o $@.new ./server
	mv $@.new $@

$(BRIDGE): native/*.cpp native/*.h
	mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $(BRIDGE_FLAGS) -shared native/*.cpp -o $@.new
	mv $@.new $@

test: all
	go test -count=1 ./...
	$(PYTHON) tests/integration.py

package: test
	$(PYTHON) tests/package.py

clean:
	rm -f $(SERVER) $(BRIDGE)
