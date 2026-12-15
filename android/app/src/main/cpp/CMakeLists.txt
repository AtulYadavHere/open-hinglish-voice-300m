cmake_minimum_required(VERSION 3.22.1)
project(ubvy_core LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(UBVY_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(UBVY_RUNTIME_DIR "${UBVY_ROOT_DIR}/runtime")
set(UBVY_LLAMA_DIR "${UBVY_ROOT_DIR}/third_party/llama.cpp")

if(NOT EXISTS "${UBVY_RUNTIME_DIR}/src/daemon.cpp")
    message(FATAL_ERROR "Missing UBVY runtime directory at ${UBVY_RUNTIME_DIR}")
endif()
if(NOT EXISTS "${UBVY_LLAMA_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Missing llama.cpp source directory at ${UBVY_LLAMA_DIR}")
endif()

# Build llama.cpp + ggml statically inside libubvy_core.so (zero extra runtime libs).
# Always compile native inference engines at -O3 even in Android Debug APKs (-O0 takes ~69s for prefix eval).
set(CMAKE_C_FLAGS_DEBUG "-O3 -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_DEBUG "-O3 -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_C_FLAGS_RELWITHDEBINFO "-O3 -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O3 -DNDEBUG" CACHE STRING "" FORCE)
if(ANDROID_ABI STREQUAL "arm64-v8a")
    set(GGML_CPU_ARM_ARCH "armv8.2-a+dotprod+fp16" CACHE STRING "" FORCE)
endif()
add_compile_options(-O3 -DNDEBUG)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
set(LLAMA_HTTPLIB OFF CACHE BOOL "" FORCE)
set(GGML_LLAMAFILE OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_CPU_ALL_VARIANTS OFF CACHE BOOL "" FORCE)

add_subdirectory("${UBVY_LLAMA_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/llama_cpp_build" EXCLUDE_FROM_ALL)

set(UBVY_CORE_SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/ubvy_jni.cpp"
    "${UBVY_RUNTIME_DIR}/src/audio_dsp.cpp"
    "${UBVY_RUNTIME_DIR}/src/guardrails.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/"
)
# Exact core source list (excludes desktop CLI main.cpp / e2e_replay.cpp / benchmark_llm.cpp)
list(REMOVE_ITEM UBVY_CORE_SRCS "${CMAKE_CURRENT_SOURCE_DIR}/")
list(APPEND UBVY_CORE_SRCS
    "${UBVY_RUNTIME_DIR}/src/hindi_itn.cpp"
    "${UBVY_RUNTIME_DIR}/src/dual_ipa_g2p.cpp"
    "${UBVY_RUNTIME_DIR}/src/matcha_frontend.cpp"
    "${UBVY_RUNTIME_DIR}/src/phonon_tts.cpp"
    "${UBVY_RUNTIME_DIR}/src/engines.cpp"
    "${UBVY_RUNTIME_DIR}/src/daemon.cpp"
)

add_library(ubvy_core SHARED ${UBVY_CORE_SRCS})

target_include_directories(ubvy_core PRIVATE
    "${UBVY_RUNTIME_DIR}/include"
    "${UBVY_LLAMA_DIR}/include"
    "${UBVY_LLAMA_DIR}/ggml/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime/include"
)

# Use dlopen("libcactus.so") path in engines.cpp (no UBVY_WITH_CACTUS_HEADER stub)
target_compile_definitions(ubvy_core PRIVATE
    UBVY_WITH_LLAMA_CPP
    UBVY_WITH_ORT_C_API
    UBVY_ANDROID=1
)

target_compile_options(ubvy_core PRIVATE
    -O2
    -Wall
    -Wextra
    -Werror=return-type
    -fPIC
)

set(UBVY_JNILIBS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/${ANDROID_ABI}")

add_library(ubvy_onnxruntime SHARED IMPORTED)
set_target_properties(ubvy_onnxruntime PROPERTIES
    IMPORTED_LOCATION "${UBVY_JNILIBS_DIR}/libonnxruntime.so"
)

find_library(ANDROID_LOG_LIB log)
find_library(ANDROID_LIB android)

target_link_directories(ubvy_core PRIVATE
    "${UBVY_JNILIBS_DIR}"
)

target_link_options(ubvy_core PRIVATE
    "-Wl,-z,max-page-size=16384"
)

target_link_libraries(ubvy_core PRIVATE
    llama
    ggml
    cactus
    ptts_ffi
    ubvy_onnxruntime
    ${ANDROID_LOG_LIB}
    ${ANDROID_LIB}
    dl
    m
)
