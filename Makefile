BIN := addons/godot_mcp/bin
CXXFLAGS ?= -std=c++20 -O2 -fPIC -fvisibility=hidden -Wall -Wextra -Wpedantic
export GOCACHE ?= /tmp/godot-mcp-go-$(shell id -u)
.PHONY: all test package clean
all: $(BIN)/godot-mcp $(BIN)/bridge.so

$(BIN)/godot-mcp: server/*.go go.mod
	mkdir -p $(BIN)
	CGO_ENABLED=0 go build -buildvcs=false -trimpath -ldflags="-s -w" -o $@.new ./server
	mv $@.new $@

$(BIN)/bridge.so: native/*.cpp native/*.h
	mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) -shared native/*.cpp -o $@.new
	mv $@.new $@

test: all
	go test ./...
	python3 tests/integration.py

package: test
	python3 tests/package.py

clean:
	rm -f $(BIN)/godot-mcp $(BIN)/bridge.so
