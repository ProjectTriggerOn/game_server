SIM_FLAGS = -std=c++17 -O2 -Wall -Wextra -ffp-contract=off
CXX      = g++
CXXFLAGS = $(SIM_FLAGS) -INetwork -IThirdParty/enet/include
CXXFLAGS += -IShared
DEPFLAGS = -MMD -MP

SRCS = main.cpp Network/enet_server_network.cpp Network/game_server.cpp
OBJS = $(SRCS:.cpp=.o)
TARGET = game_server

TEST_SRCS = tests/test_main.cpp $(wildcard tests/shared/*.cpp) $(wildcard tests/server/*.cpp)
TEST_OBJS = $(patsubst %.cpp,build/obj/%.o,$(TEST_SRCS))
TEST_BIN = build/tests

# Shared tests see only Shared/; server tests may also see Network/.
SHARED_TEST_FLAGS = $(SIM_FLAGS) -IShared $(DEPFLAGS)
SERVER_TEST_FLAGS = $(SHARED_TEST_FLAGS) -INetwork

TOOLS = session_test floodtest

DIGEST_SRC = Shared/tools/sim_digest.cpp
DIGEST_BIN = build/sim_digest
SHARED_HEADERS = $(wildcard Shared/*.h)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) -o $@ -LThirdParty/enet/lib -lenet -lpthread

%.o: %.cpp
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/obj/tests/test_main.o: tests/test_main.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(SHARED_TEST_FLAGS) -c $< -o $@

build/obj/tests/shared/%.o: tests/shared/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(SHARED_TEST_FLAGS) -c $< -o $@

build/obj/tests/server/%.o: tests/server/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(SERVER_TEST_FLAGS) -c $< -o $@

# Test units only: v1 server objects must stay out until the v2 port, because
# they would collide with Shared/ on the same type names at link time.
$(TEST_BIN): $(TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(TEST_OBJS) -o $@ -LThirdParty/enet/lib -lenet -lpthread

test: $(TEST_BIN)
	./$(TEST_BIN)

digest: $(DIGEST_BIN)

$(DIGEST_BIN): $(DIGEST_SRC) $(SHARED_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(SIM_FLAGS) -IShared $< -o $@

tools: $(TOOLS)

session_test: tools/session_test.cpp
	$(CXX) $(CXXFLAGS) $< -o $@ -LThirdParty/enet/lib -lenet -lpthread

floodtest: tools/flood_client.cpp
	$(CXX) $(CXXFLAGS) $< -o $@ -LThirdParty/enet/lib -lenet -lpthread

DEPS = $(OBJS:.o=.d) $(TEST_OBJS:.o=.d)
-include $(DEPS)

clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(TOOLS)
	rm -rf build

.PHONY: all clean test digest tools
