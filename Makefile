SIM_FLAGS = -std=c++17 -O2 -Wall -Wextra -ffp-contract=off
CXX      = g++
CXXFLAGS = $(SIM_FLAGS) -INetwork -IThirdParty/enet/include
CXXFLAGS += -IShared
DEPFLAGS = -MMD -MP

SRCS = main.cpp Network/enet_server_network.cpp Shared/server/game_server.cpp
OBJS = $(patsubst %.cpp,build/obj/%.o,$(SRCS))
SERVER_OBJS = $(filter-out build/obj/main.o,$(OBJS))
TARGET = game_server

TEST_SRCS = tests/test_main.cpp $(wildcard tests/shared/*.cpp) $(wildcard tests/server/*.cpp)
TEST_OBJS = $(patsubst %.cpp,build/obj/%.o,$(TEST_SRCS))
TEST_BIN = build/tests

# Shared tests see only Shared/; server tests may also see Network/.
SHARED_TEST_FLAGS = $(SIM_FLAGS) -IShared $(DEPFLAGS)
SERVER_TEST_FLAGS = $(SHARED_TEST_FLAGS) -INetwork

TOOLS = session_test floodtest bot_client

DIGEST_SRC = Shared/tools/sim_digest.cpp
DIGEST_BIN = build/sim_digest
SHARED_HEADERS = $(wildcard Shared/*.h)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) -o $@ -LThirdParty/enet/lib -lenet -lpthread

build/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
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

# The tests exercise the v2 GameServer, so they link the server objects (all
# but main.o). The headless tools are opt-in via `make tools`.
$(TEST_BIN): $(TEST_OBJS) $(SERVER_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(TEST_OBJS) $(SERVER_OBJS) -o $@ -LThirdParty/enet/lib -lenet -lpthread

test: $(TEST_BIN)
	./$(TEST_BIN)

digest: $(DIGEST_BIN)

$(DIGEST_BIN): $(DIGEST_SRC) $(SHARED_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(SIM_FLAGS) -IShared $< -o $@

tools: $(TOOLS)

session_test: tools/session_test.cpp tools/lab_port.h $(SHARED_HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@ -LThirdParty/enet/lib -lenet -lpthread

floodtest: tools/flood_client.cpp tools/lab_port.h $(SHARED_HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@ -LThirdParty/enet/lib -lenet -lpthread

bot_client: tools/bot_client.cpp tools/lab_port.h $(SHARED_HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@ -LThirdParty/enet/lib -lenet -lpthread

DEPS = $(OBJS:.o=.d) $(TEST_OBJS:.o=.d)
-include $(DEPS)

clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(TOOLS)
	rm -rf build

.PHONY: all clean test digest tools
