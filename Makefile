CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Ithird_party/gl_headless -Ithird_party -Ithird_party/lua -Isrc
DEPFLAGS := -MMD -MP
LDFLAGS ?= -lpthread -ldl
BUILD ?= build

MINIZ_C := third_party/miniz.c third_party/miniz_tdef.c third_party/miniz_tinfl.c
CORE_CPP := $(filter-out src/main.cpp src/app_main.cpp src/server_main.cpp src/tests.cpp,$(wildcard src/core/*.cpp))
C_SRCS := $(MINIZ_C)
CPP_SRCS := third_party/gl_stub.cpp third_party/gl_api.cpp $(CORE_CPP) src/main.cpp third_party/lua/onelua.cpp
COMMON_OBJ := $(addprefix $(BUILD)/,$(C_SRCS:.c=.o)) $(addprefix $(BUILD)/,$(CPP_SRCS:.cpp=.o))
ALL := $(BUILD)/encombat $(BUILD)/encombat_server $(BUILD)/encombat_tests

all: $(ALL)

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD)/encombat: $(COMMON_OBJ) $(BUILD)/src/app_main.o
	$(CXX) $^ -o $@ $(LDFLAGS)

$(BUILD)/encombat_server: $(COMMON_OBJ) $(BUILD)/src/server_main.o
	$(CXX) $^ -o $@ $(LDFLAGS)

$(BUILD)/encombat_tests: $(COMMON_OBJ) $(BUILD)/src/tests.o
	$(CXX) $^ -o $@ $(LDFLAGS)

assets:
	python3 tools/make_assets.py --out data

test: $(BUILD)/encombat_tests assets
	$(BUILD)/encombat_tests --data data

run: $(BUILD)/encombat assets
	$(BUILD)/encombat --data data

run_server: $(BUILD)/encombat_server assets
	$(BUILD)/encombat_server --data data

-include $(COMMON_OBJ:.o=.d) $(BUILD)/src/app_main.d $(BUILD)/src/server_main.d $(BUILD)/src/tests.d

clean:
	rm -rf $(BUILD)

.PHONY: all assets test run run_server clean
