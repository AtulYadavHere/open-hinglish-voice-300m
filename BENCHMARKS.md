# Benchmarks & Honest Baseline Measurements

All benchmarks below were measured on CPU without GPU acceleration, using the exact C++20 inference adapters shipped in `runtime/`.

---

## 1. Hinglish Multi-Turn Q1–Q5 Brain Evaluation (`benchmarks/eval_5q_hinglish.cpp`)

**System Prompt (Clean Hindi):**
> `मेरा नाम नेहा है और मैं एक मददगार हिंदी वॉइस असिस्टेंट हूँ। हमेशा सीधे, सरल और छोटे वाक्यों में जवाब दो।`

| Question | Untuned `Gemma-3 270M IT` (`Q4_0`, Single-Turn) | Untuned `Gemma-3 270M IT` (`Q4_0`, Multi-Turn Chained) | Untuned `Qwen2.5-0.5B-Instruct` (`Q4_0`) | Experimental `116M` Narrow Telecall SFT (Clean Prompt) |
| --- | --- | --- | --- | --- |
| **Q1:** तुम्हारा नाम क्या है? | `मेरा नाम नेहा है।` | `मेरा नाम नेहा है।` | `मेरा नाम है एक मददगार हिंदी वॉइस असिस्टेंट हूं।` | `जी, हमारे यहाँ नंबर छपता है, माफ़ी।` |
| **Q2:** सिर्फ अपना नाम बताओ | `ज़रूर, मैं आपकी मदद कर सकता हूँ। मुझे अपना नाम बताओ।` | `मुझे नहीं पता।` | `मेरा नाम नहीं है और मैं एक मददगार हूं...` | `जी, अगर आपकी दुकान का नाम किसी और से चढ़ गया है।` |
| **Q3:** तुम क्या काम करती हो? | `मैं आपकी मदद करने के लिए यहाँ हूँ।` | `मुझे नहीं पता।` | `मैं एक असिसिस्टेंट हूं। मैं एक नाम और एक वाक्य दो रहूं।` | `जी, मैं एआई सहायक हूँ, इंसान से बात कराना चाहें तो करा सकती हूँ।` |
| **Q4:** नमस्ते, कैसे हो? | `नमस्ते नेहा! मैं यहाँ हूँ। मैं आपकी मदद करने के लिए यहाँ हूँ।` | `मुझे नहीं पता।` | `नमस्ते, मेरा नाम नहीं है और मैं एक मददगार हूं...` | `जी, मैं एआई सहायक हूँ, इंसान से बात करानी हो तो बताइए।` |
| **Q5:** मुझे दो मिनट का डेमो देखना है | `ठीक है, मैं आपकी मदद कर सकता हूँ। मैं आपको दो मिनट का डेमो दूंगा।` | `मुझे नहीं पता।` | `मेरा नाम नहीं है और मैं एक मददगार हिंदी वॉइस असिस्टेंट हूँ।` | `जी, एक डेमो का समय बता दीजिए, कल दोपहर दो बजे दिखाऊँ?` |
| **CPU Speed (2 threads)** | `~35–43 tok/s` | `~42–52 tok/s` | `~30–32 tok/s` | `~45+ tok/s` |

### Key Takeaways for Contributors
1. **Why the narrow `116M` SFT failed open conversation:** Training 100% on narrow domain scripts caused catastrophic forgetting of general Hindi instructions (`Q1` → wrong-number / DNC responses). A `70/30` (general Hinglish chat + domain task) mix is essential.
2. **Why `Gemma-3 270M IT` needs targeted Hindi SFT/LoRA:** On single turns (`Q1/Q3/Q4/Q5`), `Gemma-3 270M` preserves clean Devanagari grammar and hits `~42–52 tok/s` on CPU, **but** under multi-turn conversation history, one hesitant `"मुझे नहीं पता।"` propagates across all subsequent turns (`Q3..Q5`).
3. **Why raw Devanagari token penalty broke `Qwen2.5-0.5B`:** Naive token repetition penalties subtract from UTF-8 subword/halant bytes (`्`, `ा`, `ी`), causing corrupted spellings (`"एकिस"`). Pure greedy or word-level repetition guards are required for Devanagari.

---

## 2. On-Device Android Hardware Measurements (`arm64-v8a`)

Tested on a budget MediaTek Dimensity 700 (`MT6833`, Android 14, `arm64-v8a`) device running the full Jetpack Compose + C++20 JNI pipeline:

| Metric | Unoptimized Debug CMake (`-O0`) | Optimized Native (`-O3 -DNDEBUG` + `armv8.2-a+dotprod+fp16`) |
| --- | --- | --- |
| **Shruti STT Load** | `~153 ms` | **`~118 ms`** |
| **LLM Load + KV Prefix Snapshot** | `69.3 s` | **`~3.06 s`** (`0.58 s` load + `~3.06 s` prefix eval; `1.26 s` on repeat runs) |
| **Phonon TTS Load (`Q4K`)** | `~291 ms` | **`~271 ms`** |
| **Total Cold App Engine Init** | `~70 s` | **`~4.0 s`** |
| **Process Memory (`dumpsys meminfo`)** | `> 830 MB RSS` | **`~514 MB RSS`** (`Native Heap PSS ~269 MB`, `Compose/GL ~87 MB`) |
| **APK Size (0 bundled weights)** | `110.12 MB` | **`101.72 MB`** (includes 4 native `.so` runtimes) |

*Note on memory:* Shrinking TTS + Brain inside our `< 300M` goal will pull total native heap PSS down from `~269 MB` toward `< 180 MB` so even 3 GB RAM / Android 8–11 phones run comfortably.

---

## 3. TTS Engine Trade-Offs Observed

| Engine | Params / Size | License | Audio Quality & Speed | Status |
| --- | --- | --- | --- | --- |
| **Phonon-40M-hi (`Q4K`)** | `~40M` (`60.4 MB`) | `CC-BY-NC-4.0` | Natural Hindi prosody, fast in-process FFI (`libptts_ffi.so`). | **Blocked for commercial use by NC license.** |
| **Matcha-12M + HiFiGAN-224** | `~15M–22M` (`~22.5 MB` ONNX) | Apache-2.0 / MIT | Fast on CPU (`RTF ~0.19–0.22`), zero license risk, **but** sounded metallic/robotic in early distills. | **Needs clean 16kHz/24kHz Apache-2.0 acoustic+vocoder recipe.** |
