# Community Outreach Posts (Ready to Copy & Paste)

Replace `<REPO_URL>` with your live GitHub repository URL after pushing.

---

## 1. Reddit (`r/LocalLLaMA` / `r/IndianDevelopers`)

**Title:** I built a working 100% offline Hindi/Hinglish Speech-to-Speech Android app in C++20—here are the exact models that broke, our benchmarks, and why I need help cracking `<300M` total params

**Body:**
Voice AI shouldn't belong only to people who can pay cloud API bills in dollars.

Across India, millions of small shopkeepers and everyday people run everything on an ₹8,000 Android phone and patchy mobile data. I'm not a funded lab—I built this on a single laptop and a budget MediaTek Android phone: a zero-Python C++20 pipeline (`Silero VAD + 5-state half-duplex echo lock + Shruti W4A8 STT + llama.cpp + streaming TTS`) wrapped in a dark Jetpack Compose Voice-Orb APK.

It compiles, boots in ~4 seconds on a budget Android 14 phone, eliminates speakerphone self-echo loops, and passes 12/12 C++ loopback tests. **Now I've hit the two bottlenecks I can't crack alone, so I'm open-sourcing the entire codebase under Apache-2.0:**

1. **The Brain (`<= 200M` GGUF, Apache-2.0):**
   - Our narrow `116M` SFT overfit badly (answers *"तुम्हारा नाम क्या है?"* with unrelated scripted lines).
   - Untuned `Gemma-3 270M IT (Q4_0)` answers Turn 1 cleanly (`"मेरा नाम नेहा है।"`) at 42–52 tok/s on CPU, but collapses to `"मुझे नहीं पता।"` in multi-turn chat.
   - Untuned `Qwen2.5-0.5B` suffers Devanagari halant distortion under naive repetition penalties.
   - **What we need:** A clean multi-turn Hindi/Hinglish `<= 200M` brain (e.g., tokenizer-extended SmolLM2-135M CPT+SFT or properly mixed 70/30 SFT on Gemma-3 270M).

2. **The Voice (`<= 40M` Streaming Hindi TTS, Commercial-Safe):**
   - `Phonon-40M-hi` sounds great on phone CPU, **but** its `CC-BY-NC-4.0` license blocks commercial builders.
   - Early `Matcha-12M` + `HiFiGAN` distills were fast (`0.2x RTF`) and Apache-2.0, but sounded metallic.

Every failure, our exact Q1–Q5 benchmark harness, the full C++20 runtime, and Android APK source are live here:
**<REPO_URL>**

If you train tiny multilingual LLMs, build edge TTS, or love hacking on C++/Android voice pipelines, check out our 4 `help wanted` issues and jump in!

---

## 2. Hugging Face / GitHub Discussions

**Title:** Open Challenge: Complete `<300M` Commercial-Safe Offline Hindi/Hinglish Speech-to-Speech Stack (C++20 + Android APK Live)

**Body:**
We just open-sourced **Open Hinglish Voice (`<REPO_URL>`)** under **Apache-2.0**—a complete offline C++20 + Jetpack Compose Android `arm64-v8a` speech-to-speech runtime built for low-end devices (`~514 MB` total app RSS, `~4s` cold init on MediaTek Dimensity).

- **STT:** Solved via `udgamlabs/Shruti` (`29.5 MB`, Apache-2.0) + deterministic Hindi ITN.
- **Audio Coordination:** Solved via 5-state half-duplex turn lock + `AudioTrack` drain + `450 ms` room cooldown + VAD RMS/duration gates.
- **Open Research Bounties (Community `help wanted`):**
  - **Issue #1:** `<= 200M` Apache-2.0 multi-turn Hindi/Hinglish GGUF passing our C++ Q1–Q5 benchmark (`benchmarks/eval_5q_hinglish.cpp`).
  - **Issue #2:** `<= 40M` commercial-safe (`Apache-2.0` / `MIT`) streaming Hindi/Hinglish TTS with clean aspirated stops.
  - **Issue #3:** Open 50K spoken Devanagari Hinglish multi-turn dataset (`1–2` sentences/turn).
  - **Issue #4:** Cross-platform builds (Linux/PipeWire, Raspberry Pi ARM64, Android 8–16 low-RAM).

If you'd like to collaborate on training, datasets, or C++/ONNX runtime optimization, pick an issue or drop your benchmark outputs directly on the repo!

---

## 3. X / LinkedIn

**Post:**
Voice AI shouldn't require a cloud GPU or dollar API bills for someone using an ₹8,000 Android phone.

Over the last weeks on a single laptop + budget Android phone, I built an open offline Hindi/Hinglish Speech-to-Speech engine in C++20 + Jetpack Compose—fixing speakerphone echo loops, VAD triggers, and cold startup down to ~4s with zero internet calls.

Now I'm open-sourcing the full runtime & Android app under Apache-2.0 so we can solve the final `<300M` parameter milestone together:
✅ Offline STT + Hindi ITN (solved)
✅ Echo-free C++20 + Android Voice-Orb runtime (12/12 tests passing)
🔍 Need community help: `<200M` multi-turn Hinglish LLM + `<40M` commercial-safe streaming Hindi TTS

Honest failures, raw Q1–Q5 benchmarks, and 4 `help wanted` issues are all live:
<REPO_URL>

#OpenSource #EdgeAI #OfflineAI #HindiAI #VoiceAI #LocalLLM #Cpp #AndroidDev
