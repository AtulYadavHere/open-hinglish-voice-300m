CXX ?= g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Werror=return-type -fPIC -Iinclude -pthread
LDFLAGS := -pthread -lm -ldl

# Optional external native dependencies (override via environment or make arguments)
LLAMA_SRC_DIR ?= $(CURDIR)/../third_party/llama.cpp
LLAMA_BUILD_DIR ?= $(LLAMA_SRC_DIR)/build
ifneq ("$(wildcard $(LLAMA_BUILD_DIR)/bin/libllama.so)","")
	CXXFLAGS += -DUBVY_WITH_LLAMA_CPP -I$(LLAMA_SRC_DIR)/include -I$(LLAMA_SRC_DIR)/ggml/include
	LDFLAGS += -L$(LLAMA_BUILD_DIR)/bin -Wl,-rpath,$(LLAMA_BUILD_DIR)/bin -lllama -lggml -lggml-base -lggml-cpu
endif

# Auto-detect native Cactus needle header if specified via CACTUS_INCLUDE_DIR
CACTUS_INCLUDE_DIR ?= $(CURDIR)/../third_party/cactus
ifneq ("$(wildcard $(CACTUS_INCLUDE_DIR)/cactus.h)","")
	CXXFLAGS += -DUBVY_WITH_CACTUS_HEADER -I$(CACTUS_INCLUDE_DIR)
endif

# Auto-detect native ONNX Runtime C API header & shared library
ORT_INCLUDE_DIR ?= $(CURDIR)/../third_party/onnxruntime/include
ORT_DEFAULT_LIB ?= libonnxruntime.so
ifneq ("$(wildcard $(ORT_INCLUDE_DIR)/onnxruntime_c_api.h)","")
	CXXFLAGS += -DUBVY_WITH_ORT_C_API -I$(ORT_INCLUDE_DIR) -DUBVY_ORT_DEFAULT_LIB=\"$(ORT_DEFAULT_LIB)\"
endif

BUILD_DIR := build
CORE_SRCS := \
	src/audio_dsp.cpp \
	src/guardrails.cpp \
	src/hindi_itn.cpp \
	src/dual_ipa_g2p.cpp \
	src/matcha_frontend.cpp \
	src/phonon_tts.cpp \
	src/engines.cpp \
	src/daemon.cpp

CORE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))

.PHONY: all test clean

all: $(BUILD_DIR)/libubvy_voice.so $(BUILD_DIR)/ubvy_voice_daemon $(BUILD_DIR)/ubvy_runtime_tests $(BUILD_DIR)/ubvy_llm_bench $(BUILD_DIR)/ubvy_e2e_replay

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/libubvy_voice.so: $(CORE_OBJS) | $(BUILD_DIR)
	$(CXX) -shared -o $@ $(CORE_OBJS) $(LDFLAGS)

$(BUILD_DIR)/ubvy_voice_daemon: $(CORE_OBJS) src/main.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $(CORE_OBJS) src/main.cpp $(LDFLAGS)

$(BUILD_DIR)/ubvy_runtime_tests: $(CORE_OBJS) tests/test_runtime.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $(CORE_OBJS) tests/test_runtime.cpp $(LDFLAGS)

$(BUILD_DIR)/ubvy_llm_bench: $(CORE_OBJS) src/benchmark_llm.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $(CORE_OBJS) src/benchmark_llm.cpp $(LDFLAGS)

$(BUILD_DIR)/ubvy_e2e_replay: $(CORE_OBJS) src/e2e_replay.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $(CORE_OBJS) src/e2e_replay.cpp $(LDFLAGS)

test: $(BUILD_DIR)/ubvy_runtime_tests $(BUILD_DIR)/libubvy_voice.so $(BUILD_DIR)/ubvy_voice_daemon $(BUILD_DIR)/ubvy_llm_bench $(BUILD_DIR)/ubvy_e2e_replay
	./$(BUILD_DIR)/ubvy_runtime_tests

clean:
	rm -rf $(CORE_OBJS) src/*.o $(BUILD_DIR)
