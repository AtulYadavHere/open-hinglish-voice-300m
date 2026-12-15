# Open Hinglish Voice (`< 300M` Offline Speech-to-Speech Stack)

> **Mission:** Build the world's first **100% offline, commercial-safe (Apache-2.0 / MIT), under-300M-parameter Hindi & Hinglish Speech-to-Speech AI** that runs smoothly on any budget ₹8,000 Android phone, Linux box, or Raspberry Pi—with zero cloud API fees.

---

## Why This Exists

**Voice AI shouldn't belong only to people who can pay cloud bills in dollars.**

Across India, millions of small shopkeepers, neighborhood clinics, everyday workers, and local businesses still run their lives on a budget Android phone and patchy mobile data. Every "AI voice agent" today expects fast fiber, cloud GPUs, and per-minute API fees that price out the very people who need help the most.

I didn't start this project in a funded lab. I built it piece by piece on a single laptop and a budget Android phone—debugging C++20 audio loops, fighting echo on speakerphone, testing tiny models that failed badly, and refusing to quit—until a full offline Hindi/Hinglish speech-to-speech pipeline finally ran inside one Android APK with zero cloud calls.

**Now we've hit the hardest frontier—and I cannot crack it alone:** building a **complete, commercial-safe, under-300M-parameter Speech-to-Speech stack (STT + Brain + TTS)** that genuinely understands and speaks natural Hindi & Hinglish on *any* low-end device.

The runtime works. The Android APK works. The honest failures are documented right here so nobody wastes the weeks I wasted. If you believe voice intelligence should run offline in every pocket—not rent-locked in a cloud—fork this repo, pick an open challenge, and let's build India's first true sub-300M open offline voice AI together.

---

## Architecture Overview

```text
  Microphone (16 kHz s16le)
         │
         ▼
  ┌───────────────────────────────────────────────────────────┐
  │  Core 0: Audio DSP & Half-Duplex Echo Gate                │
  │  • Lock-free SPSC rings (960 KB RX / 256 KB TX)           │
  │  • Silero-style VAD + RMS floor (0.02) + 320 ms min speech│
  │  • 5-state lock: IDLE→LISTENING→THINKING→SPEAKING→COOLDOWN│
  │  • Gates mic during THINKING/SPEAKING + 450 ms room tail  │
  └──────────────────────────┬────────────────────────────────┘
                             │ EOU turn PCM
                             ▼
  ┌───────────────────────────────────────────────────────────┐
  │  Core 1: Serialized Offline AI Pipeline                   │
  │  1. STT (~30–55M, W4A8 via Cactus C API) + Hindi ITN      │
  │  2. Brain (Target <= 200M GGUF via llama.cpp)             │
  │     • Auto-detects chat template vs. constrained GBNF     │
  │     • Rolling 3-turn history + <50 us pre-TTS guardrails  │
  │  3. Streaming TTS (~20–40M) + 24 kHz → 16 kHz resampler   │
  └──────────────────────────┬────────────────────────────────┘
                             │ Clause-crossfaded PCM
                             ▼
                     Phone Speaker / AudioTrack
                     (Tap orb anytime to interrupt)
```

---

## What Already Works Today (Proven)

- **Zero-Python C++20 Voice Runtime (`runtime/`):** Lock-free SPSC rings, 5-state half-duplex coordinator (eliminating speakerphone self-echo loops), deterministic Hindi ITN (`< 0.2 ms`), dual-route Devanagari IPA G2P, and **12/12 passing native C++ unit/loopback tests**.
- **Android `arm64-v8a` Consumer Voice-Orb APK (`android/`):** Dark Jetpack Compose UI with audio-reactive waveform orb, Tap-to-Interrupt, Hands-Free VAD or Push-to-Talk, in-app `.zip` / `.gguf` model importer, and runtime model hot-swapping (verified running cold-to-ready in ~2.2–4s on a MediaTek Dimensity budget Android 14 phone).
- **Pluggable Model Adapters:** Clean C++ interfaces (`ISttEngine`, `ILlmEngine`, `ITtsEngine`) supporting `.cact` STT, any `.gguf` LLM (`llama_chat_apply_template` + optional GBNF), and FFI / ONNX TTS engines.

---

## Honest Field Notes — What We Tested & What Failed

We are sharing every dead end transparently so contributors can focus immediately on the two open unsolved pieces:

| Layer | Models Tested | Result & Honest Verdict | Status |
| --- | --- | --- | --- |
| **STT** | **Shruti** (`29.5 MB` `.cact`, Apache-2.0) | Fast on CPU (`~138 ms` load, clean Hindi/Hinglish decoding + deterministic Hindi ITN). | **Solved** |
| **Brain (LLM)** | Custom `116M` pruned SFT + `Gemma-3 270M IT` (`Q4_0`) + `Qwen2.5-0.5B-Instruct` (`Q4_0`) | • Custom `116M` overfit badly to narrow scripts.<br>• Untuned `Gemma-3 270M IT` answers Q1 cleanly (`"मेरा नाम नेहा है।"`) at `42–52 tok/s`, but breaks into `"मुझे नहीं पता।"` across multi-turn follow-ups.<br>• `Qwen2.5-0.5B` suffers broken Devanagari halants/repetition and prompt leakage. | **HELP WANTED (`<= 200M`)** |
| **TTS** | `Phonon-40M-hi` (`60.4 MB` Q4K) vs. custom `Matcha-12M` + `Vocos-6M` / `HiFiGAN-224` (`22.5M`) | • `Phonon-40M-hi` sounds natural & fast on phone CPU, **but is `CC-BY-NC-4.0` (blocks commercial use)**.<br>• Custom `Matcha-12M` + `HiFiGAN-224` is 100% Apache-2.0, but sounded metallic/robotic in early training. | **HELP WANTED (`<= 40M`, Commercial-Safe)** |

See [BENCHMARKS.md](./BENCHMARKS.md) for the exact Q1–Q5 raw outputs and latency/memory measurements.

---

## Target `< 300M` Total Parameter Budget

| Component | Parameter Target | Disk / Quant Footprint | Runtime Role | Target Latency (Budget CPU) |
| --- | --- | --- | --- | --- |
| **STT** | `30M – 55M` | `~30 MB` (W4A8) | Streaming/burst Hindi + Hinglish ASR | `< 200 ms` post-EOU |
| **Brain (LLM)** | `135M – 200M` | `~85 – 145 MB` (`Q4_0`/`Q8_0` GGUF) | Natural 1–2 sentence Hinglish conversation | `< 250 ms` TTFT (`>= 20 tok/s`) |
| **TTS** | `20M – 45M` | `~25 – 45 MB` (Q4/INT8) | Natural Devanagari/Hinglish voice | `RTF < 0.35x` |
| **Total Stack** | **`<= 300M`** | **`<= 220 MB` on disk** | **End-to-end `< 450 MB` RAM** | **`< 900 ms` EOU → Audio** |

---

## Quickstart

### 1. Build & Test the C++20 Runtime (Linux / WSL)
```bash
# Optional: point LLAMA_SRC_DIR / LLAMA_BUILD_DIR to a built llama.cpp checkout
cd runtime
make test
```
Expected: `ALL 12 NATIVE RUNTIME TESTS PASSED`

### 2. Run the Reproducible Hinglish Q1–Q5 Benchmark
```bash
# Evaluate any GGUF directly through our exact C++ runtime adapter
cat benchmarks/README.md
```

### 3. Build the Android APK (`arm64-v8a`)
```bash
# Clones upstream llama.cpp, fetches ONNX Runtime AAR, and compiles :app:assembleDebug
bash scripts/build_android.sh
```
See [scripts/download_models.sh](./scripts/download_models.sh) to stage local models into `models/` and [scripts/pack_android_models_zip.ps1](./scripts/pack_android_models_zip.ps1) to package a ZIP you can import straight inside the app (no ADB required for end users).

---

## How You Can Help Today

We opened **4 concrete `help wanted` issues**—pick the one that fits your superpower:

1. **Issue #1 (`[ML / Training]`):** Train a true `<= 200M` Hindi/Hinglish multi-turn conversational GGUF (Apache-2.0) that passes Q1–Q5 without overfitting or collapsing.
2. **Issue #2 (`[TTS / Audio]`):** Build or fine-tune a natural, commercial-safe (`Apache-2.0` / `MIT`) streaming Hindi/Hinglish TTS `<= 40M` params.
3. **Issue #3 (`[Data]`):** Curate an open 50K clean multi-turn spoken Hinglish conversation dataset (Devanagari, crisp 1–2 sentence turns).
4. **Issue #4 (`[Runtime / Cross-Platform]`):** Add universal build targets & low-RAM testing across Android 8–16 phones, Linux x86_64/ARM64, and Raspberry Pi.

Read [CONTRIBUTING.md](./CONTRIBUTING.md) and [ROADMAP.md](./ROADMAP.md) to jump in. Licensed under **Apache-2.0**.
