cmake_minimum_required(VERSION 3.20)
project(ubvy_voice_runtime VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(UBVY_WITH_LLAMA_CPP "Link native llama.cpp C API" OFF)
option(UBVY_WITH_ONNXRUNTIME "Link native ONNX Runtime C++ API" OFF)
option(UBVY_WITH_CACTUS "Link native Cactus needle C API" OFF)
option(UBVY_WITH_OBOE "Link Android Oboe + ADPF" OFF)
option(UBVY_BUILD_TESTS "Build native runtime unit and loopback tests" ON)

if(DEFINED UBVY_USE_SHRUTI_ONNX AND UBVY_USE_SHRUTI_ONNX)
  message(FATAL_ERROR "Shruti-ONNX is permanently disallowed in native runtime; use Cactus needle C API.")
endif()

add_library(ubvy_voice SHARED
  src/audio_dsp.cpp
  src/guardrails.cpp
  src/hindi_itn.cpp
  src/dual_ipa_g2p.cpp
  src/matcha_frontend.cpp
  src/engines.cpp
  src/daemon.cpp
)

target_include_directories(ubvy_voice
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(UNIX AND NOT APPLE AND NOT ANDROID)
  find_package(Threads REQUIRED)
  target_link_libraries(ubvy_voice PRIVATE Threads::Threads m dl)
elseif(ANDROID)
  target_compile_definitions(ubvy_voice PUBLIC UBVY_ANDROID=1)
  find_library(log-lib log)
  target_link_libraries(ubvy_voice PRIVATE ${log-lib} m)
  if(UBVY_WITH_OBOE)
    find_package(oboe REQUIRED CONFIG)
    target_compile_definitions(ubvy_voice PUBLIC UBVY_WITH_OBOE=1)
    target_link_libraries(ubvy_voice PRIVATE oboe::oboe android)
  endif()
endif()

if(UBVY_WITH_LLAMA_CPP)
  target_compile_definitions(ubvy_voice PUBLIC UBVY_WITH_LLAMA_CPP=1)
endif()
if(UBVY_WITH_ONNXRUNTIME)
  target_compile_definitions(ubvy_voice PUBLIC UBVY_WITH_ONNXRUNTIME=1)
endif()
if(UBVY_WITH_CACTUS)
  target_compile_definitions(ubvy_voice PUBLIC UBVY_WITH_CACTUS=1)
endif()

add_executable(ubvy_voice_daemon src/main.cpp)
target_link_libraries(ubvy_voice_daemon PRIVATE ubvy_voice)

if(UBVY_BUILD_TESTS)
  enable_testing()
  add_executable(ubvy_runtime_tests tests/test_runtime.cpp)
  target_link_libraries(ubvy_runtime_tests PRIVATE ubvy_voice)
  if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_link_libraries(ubvy_runtime_tests PRIVATE Threads::Threads m)
  endif()
  add_test(NAME ubvy_runtime_tests COMMAND ubvy_runtime_tests)
endif()
