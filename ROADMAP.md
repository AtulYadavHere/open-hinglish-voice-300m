# Project Roadmap — Road to `< 300M` Universal Offline Voice AI

Our goal is a **100% open, commercial-safe (Apache-2.0 / MIT), `< 300M` total-parameter Speech-to-Speech stack** that runs locally across budget Android devices, Linux x86_64/ARM64 machines, and Raspberry Pi hardware.

---

## Phase 1: Clean Open Foundation & Reproducible Runtime (Completed)
- [x] Lock-free C++20 SPSC ring audio spine + 5-state half-duplex echo coordinator
- [x] Mobile Silero-style VAD + RMS floor + `320 ms` continuous speech gate + `450 ms` room cooldown
- [x] Jetpack Compose dark Voice-Orb Android `arm64-v8a` app with `.zip`/`.gguf` import & runtime switching
- [x] Reproducible Q1–Q5 Hinglish C++ benchmark (`benchmarks/eval_5q_hinglish.cpp`)
- [x] All 12 native C++ runtime & loopback unit tests passing (`ALL 12 NATIVE RUNTIME TESTS PASSED`)

---

## Phase 2: Solve the `< 200M` Hindi/Hinglish Brain (Open — Issue #1 & #3)
- [ ] Curate **50K+ clean multi-turn spoken Hinglish conversations** (`70%` natural daily Q&A / chitchat / reasoning + `30%` structured task/assistant turns, 1–2 short spoken sentences per turn, clean Devanagari + natural English loanwords)
- [ ] Train and benchmark open candidates (`<= 200M` active parameters):
  - **Track A:** Tokenizer-extended `SmolLM2-135M` / `Qwen2.5` sub-200M CPT + multi-turn Hinglish SFT
  - **Track B:** Clean multi-turn LoRA/SFT on `Gemma-3 270M` (or vocab-pruned `120M–180M` variant) that preserves general intelligence without collapsing to `"मुझे नहीं पता।"`
- [ ] Gate: `5/5` pass on `eval_5q_hinglish` multi-turn, `>= 20 tok/s` on budget ARMv8.2 CPU, Apache-2.0 weights published as `.gguf`

---

## Phase 3: Solve Commercial-Safe `<= 40M` Streaming Hindi TTS (Open — Issue #2)
- [ ] Evaluate and train an Apache-2.0 / MIT Hindi+Hinglish TTS strictly `<= 40M` parameters (`Piper/VITS2` compact Hindi, `Kokoro`-style distilled acoustic + `Vocos/HiFiGAN`, or `Matcha-12M` + converged `24 kHz` vocoder on clean studio Hindi/Hinglish)
- [ ] Zero metallic/62.5 Hz comb buzz, natural Hindi aspirated stops (`ख/घ/ठ/ढ/फ/भ`), seamless Hinglish word pronunciation
- [ ] Streaming chunk latency `< 250 ms` TTFA on 2-core phone CPU

---

## Phase 4: Universal Cross-Device Offline Voice OS (Open — Issue #4)
- [ ] CMake unified build for Linux (`PipeWire` / `ALSA` with `60-echo-cancel.conf`), Windows (`WASAPI`), macOS (`CoreAudio`), and Raspberry Pi 4/5 (`ARM64` NEON)
- [ ] Low-RAM Android tuning (`< 350 MB` total app PSS) supporting Android 8–16 devices down to 3 GB RAM
- [ ] Prebuilt CI release artifacts & automated device-free audio loopback smoke tests in GitHub Actions
