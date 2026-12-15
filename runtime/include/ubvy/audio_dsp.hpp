#ifndef UBVY_AUDIO_DSP_HPP
#define UBVY_AUDIO_DSP_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ubvy {

inline constexpr uint32_t kSampleRateHz = 16000;
inline constexpr size_t kMsbcFrameSamples = 120;         // 7.5 ms @ 16 kHz mSBC
inline constexpr size_t kComfortPrimeSamples = 360;      // 22.5 ms = 3 mSBC frames
inline constexpr size_t kCrossfadeSamples = 240;         // 15 ms raised-cosine inter-clause crossfade
inline constexpr size_t kBreathGapSamples = 2400;        // 150 ms inter-sentence -58 dBFS breath gap
inline constexpr size_t kPreHangupDrainSamples = 3840;   // 240 ms = 32 mSBC frames pre-hangup drain
inline constexpr size_t kBargeInFadeSamples = 80;        // 5 ms linear fade-out on barge-in

// -----------------------------------------------------------------------------
// Platform Audio I/O & Android Oboe / ADPF Header Hooks
// -----------------------------------------------------------------------------
struct AudioStreamSpec {
  uint32_t sample_rate_hz = kSampleRateHz;
  uint16_t channels = 1;
  bool voice_communication_preset = true;  // Oboe Usage::VoiceCommunication + PipeWire AEC3
  bool enable_adpf_hint = true;            // Android APerformanceHintSession on Core 0/1
};

class IAudioDevice {
 public:
  virtual ~IAudioDevice() = default;
  virtual bool open(const AudioStreamSpec& spec) = 0;
  virtual size_t read_rx(int16_t* dst, size_t max_samples) = 0;
  virtual size_t write_tx(const int16_t* src, size_t n_samples) = 0;
  virtual void close() = 0;
  virtual const char* backend_name() const noexcept = 0;
};

#if defined(__ANDROID__) || defined(UBVY_WITH_OBOE)
// Android Oboe VoiceCommunication + ADPF Thermal/Performance Hint bridge
struct AndroidOboeAdpfBridge {
  int32_t target_duration_ns = 10000000;  // 10 ms audio quantum budget
  bool aaudio_low_latency = true;
  bool session_active = false;
  bool init_hint_session(int32_t tid_audio, int32_t tid_ai) noexcept;
  void report_actual_work_ns(int64_t duration_ns) noexcept;
};
#endif

class LoopbackAudioDevice final : public IAudioDevice {
 public:
  bool open(const AudioStreamSpec& spec) override;
  size_t read_rx(int16_t* dst, size_t max_samples) override;
  size_t write_tx(const int16_t* src, size_t n_samples) override;
  void close() override;
  const char* backend_name() const noexcept override { return "loopback_s16le"; }

  void feed_synthetic_rx(const int16_t* src, size_t n_samples);
  const std::vector<int16_t>& captured_tx() const noexcept { return tx_capture_; }

 private:
  AudioStreamSpec spec_{};
  std::vector<int16_t> rx_feed_{};
  size_t rx_cursor_ = 0;
  std::vector<int16_t> tx_capture_{};
};

// -----------------------------------------------------------------------------
// Silero VAD v6 Wrapper (2 MB ONNX, DisableCpuMemArena + DisableMemPattern)
// -----------------------------------------------------------------------------
struct VadFrameResult {
  float speech_prob = 0.0f;
  bool is_speech = false;
};

class SileroVadV6 {
 public:
  SileroVadV6() = default;
  ~SileroVadV6();

  // When onnx_path is empty or UBVY_WITH_ONNXRUNTIME is OFF, uses a lightweight
  // 512-sample energy/ZCR envelope detector preserving exact Silero v6 32 ms framing.
  bool load(const std::string& onnx_path);
  void configure(float threshold, float min_rms) noexcept {
    threshold_ = threshold;
    min_rms_ = min_rms;
  }
  void reset_state() noexcept;
  VadFrameResult process_frame_512(const int16_t* pcm_512) noexcept;
  bool ort_session_active() const noexcept { return ort_active_; }
  bool mem_arena_disabled() const noexcept { return mem_arena_disabled_; }
  bool mem_pattern_disabled() const noexcept { return mem_pattern_disabled_; }

 private:
  bool ort_active_ = false;
  bool mem_arena_disabled_ = true;
  bool mem_pattern_disabled_ = true;
  float threshold_ = 0.45f;
  float min_rms_ = 0.0f;
  float hang_ema_ = 0.0f;
  std::array<float, 128> state_buf_{};  // 2x1x128 LSTM state footprint
  void* ort_env_ = nullptr;
  void* ort_session_ = nullptr;
};

// -----------------------------------------------------------------------------
// Microsecond YIN F0 Declination (W=256, 60-400 Hz) + WADA-SNR
// -----------------------------------------------------------------------------
struct ProsodyFeatures {
  float f0_hz = 0.0f;
  float f0_declination_hz_s = 0.0f;
  float wada_snr_db = 20.0f;
};

class YinAndWadaEstimator {
 public:
  static constexpr size_t kYinW = 256;
  static constexpr size_t kTauMin = kSampleRateHz / 400;  // 40
  static constexpr size_t kTauMax = kSampleRateHz / 60;   // 266
  static constexpr size_t kRequiredSamples = kYinW + kTauMax;  // 522

  // Compute YIN F0 on `pcm` (`n >= 522` samples @ 16 kHz). Returns 0 if unvoiced.
  static float estimate_f0_yin(const int16_t* pcm, size_t n) noexcept;
  static float estimate_wada_snr_db(const int16_t* pcm, size_t n) noexcept;

  ProsodyFeatures update(const int16_t* pcm, size_t n, float dt_sec) noexcept;
  void reset() noexcept;

 private:
  std::array<float, 16> f0_history_{};
  size_t hist_count_ = 0;
};

// -----------------------------------------------------------------------------
// Hinglish Closed-Clause vs Hold-Turn Endpointing State Machine
// -----------------------------------------------------------------------------
enum class EndpointDecision {
  kContinueListening = 0,
  kHoldTurn = 1,      // 850-1150 ms connector/rising-F0 hold
  kFireEndOfTurn = 2  // 180-240 ms closed clause, or 6.0 s noisy cap
};

struct EndpointConfig {
  uint32_t fast_fire_ms = 210;     // inside 180-240 ms
  uint32_t hold_turn_ms = 980;     // inside 850-1150 ms
  uint32_t noisy_cap_ms = 6000;    // 6.0 s hard ceiling
};

class HinglishEndpointer {
 public:
  static bool ends_with_hold_connector(const std::string& transcript_utf8);
  static EndpointDecision evaluate(
      uint32_t silence_ms,
      uint32_t utterance_ms,
      const ProsodyFeatures& prosody,
      const std::string& partial_transcript_utf8,
      const EndpointConfig& cfg = EndpointConfig{});
};

// -----------------------------------------------------------------------------
// Core 1 Clause Stitcher & Conditioning (mSBC/Comfort/Crossfade/Breath/Drain)
// -----------------------------------------------------------------------------
class ClauseStitcher {
 public:
  // Generate 22.5 ms (3 mSBC frames = 360 samples) of -62 dBFS pre-speech comfort noise
  static void append_comfort_prime(std::vector<int16_t>& out);

  // Append clause with 15 ms (240-sample) raised-cosine crossfade against tail of `out`
  static void append_clause_crossfade(std::vector<int16_t>& out, const std::vector<int16_t>& next_clause);

  // Generate 150 ms (2400 samples) of -58 dBFS inter-sentence breath gap
  static void append_breath_gap(std::vector<int16_t>& out);

  // Generate 240 ms (32 mSBC frames = 3840 samples) pre-hangup comfort drain
  static void append_pre_hangup_drain(std::vector<int16_t>& out);
};

}  // namespace ubvy

#endif  // UBVY_AUDIO_DSP_HPP
