# Reproducing the Hinglish Q1-Q5 Benchmark

This harness evaluates any `.gguf` model directly through our C++20 `LlamaCppLlmAdapter` using the exact same prompt formatter, chat template logic, and sampler used by the Android runtime.

## Build & Run (Linux / WSL)

1. Build `llama.cpp` shared libraries and `runtime/`:
   ```bash
   cd runtime
   make LLAMA_SRC_DIR=/path/to/llama.cpp LLAMA_BUILD_DIR=/path/to/llama.cpp/build
   ```

2. Compile and run the Q1-Q5 evaluator:
   ```bash
   cd benchmarks
   g++ -std=c++20 -O2 -I../runtime/include -I/path/to/llama.cpp/include -I/path/to/llama.cpp/ggml/include \
     -DUBVY_WITH_LLAMA_CPP eval_5q_hinglish.cpp \
     ../runtime/build/engines.o ../runtime/build/guardrails.o ../runtime/build/hindi_itn.o \
     ../runtime/build/dual_ipa_g2p.o ../runtime/build/matcha_frontend.o ../runtime/build/phonon_tts.o \
     ../runtime/build/audio_dsp.o -o eval_5q_hinglish \
     -pthread -lm -ldl -L/path/to/llama.cpp/build/bin -Wl,-rpath,/path/to/llama.cpp/build/bin \
     -lllama -lggml -lggml-base -lggml-cpu

   ./eval_5q_hinglish --gguf ../models/gemma/gemma-3-270m-it-Q4_0.gguf
   ./eval_5q_hinglish --gguf ../models/gemma/gemma-3-270m-it-Q4_0.gguf --single-turn
   ```

See [../BENCHMARKS.md](../BENCHMARKS.md) for measured baseline outputs across models.
