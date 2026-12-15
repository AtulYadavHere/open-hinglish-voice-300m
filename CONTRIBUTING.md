# Contributing to Open Hinglish Voice (`< 300M`)

Thank you for helping bring offline voice AI to everyday low-end devices! Every contribution—from fixing a 5-line C++ bug to donating 500 clean Hinglish dialogues or running a test on an old Android phone—moves the needle.

---

## Ways You Can Contribute

### 1. ML / LLM Trainers (`<= 200M` Hinglish Brain)
- Check **Issue #1** and [BENCHMARKS.md](./BENCHMARKS.md).
- Train or quantize a clean **Apache-2.0 / MIT** `.gguf` model (`<= 200M` params recommended) that handles short 1–2 sentence Devanagari Hindi/Hinglish multi-turn chat cleanly.
- Verify your GGUF directly with our C++ runtime:
  ```bash
  ./benchmarks/eval_5q_hinglish --gguf your_model.gguf
  ```
- Open a PR or comment on Issue #1 with your Hugging Face link, training recipe, `eval_5q_hinglish` output, and quantization specs.

### 2. TTS / Speech Researchers (`<= 40M` Commercial-Safe TTS)
- Check **Issue #2**.
- Help build or fine-tune a natural-sounding, non-robotic Hindi/Hinglish TTS under **Apache-2.0 / MIT / CC-BY-4.0** (no `CC-BY-NC`) that exports cleanly to ONNX or pure C/C++/Rust FFI (`16 kHz` or `24 kHz`).
- Wire it behind `ITtsEngine` in `runtime/include/ubvy/engines.hpp` and keep `make test` green.

### 3. Hinglish Dataset Curators (Issue #3)
- Contribute clean, human-sounding spoken Hinglish multi-turn dialogues (`10–25 words` per AI reply, Devanagari for Hindi + natural spoken tone, zero private PII or phone numbers).
- Format as JSONL (`{"turns": [{"user": "...", "assistant": "..."}]}`).

### 4. C++ / Android / Linux / Pi Engineers (Issue #4)
- Expand `runtime/CMakeLists.txt` for universal Linux/Windows/macOS/Raspberry Pi audio backends.
- Test the Android APK on real low-RAM devices (Android 8–16) and share `adb logcat -s UBVY_TURN` + `dumpsys meminfo` profiles.

---

## Hygiene & Code Quality Checklist

- **Zero secrets or PII:** Never commit API keys, tokens, personal phone numbers, or private datasets.
- **Keep weights out of Git:** Never commit `.gguf`, `.onnx`, `.safetensors`, `.cact`, `.so`, or `.apk` binaries—reference download URLs or build scripts instead.
- **Run native tests before opening a PR:**
  ```bash
  cd runtime && make test
  ```
- **License:** All code contributions are licensed under **Apache-2.0**.
