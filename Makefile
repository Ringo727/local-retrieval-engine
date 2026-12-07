# Build with `make`, run tests with `make test`.
# Requires a C++17 compiler (clang++ or g++) on macOS or Linux. No other dependencies.

CXX      ?= c++
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Wpedantic
CPPFLAGS += -Isrc -MMD -MP -pthread
# std::thread needs this on some linux setups (harmless on macOS)
LDFLAGS  += -pthread

BUILD := build
BIN   := bin

LIB_SRCS := $(wildcard src/*.cpp)
LIB_OBJS := $(LIB_SRCS:%.cpp=$(BUILD)/%.o)

APPS     := build_index search evaluate
APP_BINS := $(APPS:%=$(BIN)/%)
TEST_BIN := $(BIN)/run_tests

.PHONY: all test clean
# Keep object files that are built by chained pattern rules (otherwise make
# deletes them as "intermediate" and recompiles every time).
.SECONDARY:

all: $(APP_BINS) $(TEST_BIN)

$(BIN)/%: $(BUILD)/apps/%.o $(LIB_OBJS)
	@mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_BIN): $(BUILD)/tests/run_tests.o $(LIB_OBJS)
	@mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(BUILD) $(BIN)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
