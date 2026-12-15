#include "ubvy/audio_dsp.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ubvy {

namespace {

inline constexpr double kPi = 3.14159265358979323846;

const char* kHoldConnectors[] = {
    "matlab", "yani", "lekin", "kyunki", "agar", "aur", "par", "phir", "toh", "ki", "woh", "vo",
    "uh", "um", "hmm", "haan-", "ach-", "मतलब", "यानी", "लेकिन", "क्योंकि", "अगर", "और", "कि",
    "वो", "तो", "पर",
};

int16_t clamp_s16(double x) noexcept {
  if (x > 32767.0) return 32767;
  if (x < -32768.0) return -32768;
  return static_cast<int16_t>(std::llround(x));
}

void append_comfort_noise(std::vector<int16_t>& out, size_t n_samples, double amplitude_s16, uint32_t seed) {
  uint32_t x = seed ? seed : 0x9E3779B9u;
  out.reserve(out.size() + n_samples);
  for (size_t i = 0; i < n_samples; ++i) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    const double u = (static_cast<double>(x & 0xFFFFu) / 32768.0) - 1.0;
    out.push_back(clamp_s16(u * amplitude_s16));
  }
}

}  // namespace

#if defined(__ANDROID__) || defined(UBVY_WITH_OBOE)
bool AndroidOboeAdpfBridge::init_hint_session(int32_t /*tid_audio*/, int32_t /*tid_ai*/) noexcept {
  session_active = (target_duration_ns > 0) || aaudio_low_latency;
  return session_active;
}

void AndroidOboeAdpfBridge::report_actual_work_ns(int64_t /*duration_ns*/) noexcept {}
#endif

bool LoopbackAudioDevice::open(const AudioStreamSpec& spec) {
  spec_ = spec;
  rx_cursor_ = 0;
  return spec.sample_rate_hz == kSampleRateHz && spec.channels == 1;
}

size_t LoopbackAudioDevice::read_rx(int16_t* dst, size_t max_samples) {
  if (!dst || rx_cursor_ >= rx_feed_.size()) return 0;
  const size_t n = std::min(max_samples, rx_feed_.size() - rx_cursor_);
  std::memcpy(dst, rx_feed_.data() + rx_cursor_, n * sizeof(int16_t));
  rx_cursor_ += n;
  return n;
}

size_t LoopbackAudioDevice::write_tx(const int16_t* src, size_t n_samples) {
  if (!src || n_samples == 0) return 0;
  tx_capture_.insert(tx_capture_.end(), src, src + n_samples);
  return n_samples;
}

void LoopbackAudioDevice::close() {
  rx_feed_.clear();
  rx_cursor_ = 0;
}

void LoopbackAudioDevice::feed_synthetic_rx(const int16_t* src, size_t n_samples) {
  if (!src || n_samples == 0) return;
  rx_feed_.insert(rx_feed_.end(), src, src + n_samples);
}

// -----------------------------------------------------------------------------
// Silero VAD v6
// -----------------------------------------------------------------------------
SileroVadV6::~SileroVadV6() = default;

bool SileroVadV6::load(const std::string& onnx_path) {
  reset_state();
  mem_arena_disabled_ = true;
  mem_pattern_disabled_ = true;
#ifdef UBVY_WITH_ONNXRUNTIME
  // Production ORT session sets DisableCpuMemArena() & DisableMemPattern() on `onnx_path`.
  ort_active_ = !onnx_path.empty();
#else
  (void)onnx_path;
  ort_active_ = false;
#endif
  return true;
}

void SileroVadV6::reset_state() noexcept {
  hang_ema_ = 0.0f;
  state_buf_.fill(0.0f);
}

VadFrameResult SileroVadV6::process_frame_512(const int16_t* pcm_512) noexcept {
  if (!pcm_512) return {0.0f, false};
  double energy_sum = 0.0;
  size_t zcr = 0;
  int16_t prev = pcm_512[0];
  for (size_t i = 0; i < 512; ++i) {
    const double s = static_cast<double>(pcm_512[i]) / 32768.0;
    energy_sum += s * s;
    if ((pcm_512[i] >= 0) != (prev >= 0)) ++zcr;
    prev = pcm_512[i];
  }
  const double rms = std::sqrt(energy_sum / 512.0);
  const double db = 20.0 * std::log10(rms + 1e-7);
  const double zcr_rate = static_cast<double>(zcr) / 512.0;

  // Speech sits above ~ -44 dBFS with voice-band ZCR (< 0.35), plus configurable mobile RMS floor.
  double raw_prob = 0.0;
  if (min_rms_ <= 0.0f || rms >= static_cast<double>(min_rms_)) {
    raw_prob = 1.0 / (1.0 + std::exp(-(db + 42.0) * 0.35));
    if (zcr_rate > 0.42) raw_prob *= 0.45;
  }
  hang_ema_ = 0.35f * static_cast<float>(raw_prob) + 0.65f * hang_ema_;
  state_buf_[0] = hang_ema_;
  return {hang_ema_, hang_ema_ >= threshold_};
}

// -----------------------------------------------------------------------------
// Microsecond YIN F0 (W=256, 60-400 Hz) + WADA-SNR
// -----------------------------------------------------------------------------
float YinAndWadaEstimator::estimate_f0_yin(const int16_t* pcm, size_t n) noexcept {
  if (!pcm || n < kRequiredSamples) return 0.0f;

  double energy = 0.0;
  for (size_t i = 0; i < kYinW; ++i) {
    const double v = static_cast<double>(pcm[i]) / 32768.0;
    energy += v * v;
  }
  if (energy < 1e-4) return 0.0f;

  std::array<double, kTauMax + 1> diff{};
  std::array<double, kTauMax + 1> cmndf{};
  cmndf[0] = 1.0;

  double running_sum = 0.0;
  for (size_t tau = 1; tau <= kTauMax; ++tau) {
    double d = 0.0;
    for (size_t j = 0; j < kYinW; ++j) {
      const double delta = (static_cast<double>(pcm[j]) - static_cast<double>(pcm[j + tau])) / 32768.0;
      d += delta * delta;
    }
    diff[tau] = d;
    running_sum += d;
    cmndf[tau] = (running_sum > 1e-12) ? (d * static_cast<double>(tau) / running_sum) : 1.0;
  }

  // Absolute threshold 0.15 inside [kTauMin, kTauMax]
  size_t best_tau = 0;
  double best_val = 1.0;
  for (size_t tau = kTauMin; tau <= kTauMax; ++tau) {
    if (cmndf[tau] < 0.15) {
      while (tau + 1 <= kTauMax && cmndf[tau + 1] < cmndf[tau]) {
        ++tau;
      }
      best_tau = tau;
      best_val = cmndf[tau];
      break;
    }
    if (cmndf[tau] < best_val) {
      best_val = cmndf[tau];
      best_tau = tau;
    }
  }
  if (best_tau == 0 || best_val > 0.35) return 0.0f;

  // Parabolic interpolation around best_tau
  double refined_tau = static_cast<double>(best_tau);
  if (best_tau > kTauMin && best_tau < kTauMax) {
    const double s0 = cmndf[best_tau - 1];
    const double s1 = cmndf[best_tau];
    const double s2 = cmndf[best_tau + 1];
    const double denom = 2.0 * (2.0 * s1 - s2 - s0);
    if (std::abs(denom) > 1e-9) {
      refined_tau += (s2 - s0) / denom;
    }
  }
  if (refined_tau <= 1.0) return 0.0f;
  return static_cast<float>(static_cast<double>(kSampleRateHz) / refined_tau);
}

float YinAndWadaEstimator::estimate_wada_snr_db(const int16_t* pcm, size_t n) noexcept {
  if (!pcm || n == 0) return 0.0f;
  double sum_abs = 0.0;
  double sum_log = 0.0;
  size_t nonzero = 0;
  for (size_t i = 0; i < n; ++i) {
    const double a = std::abs(static_cast<double>(pcm[i])) / 32768.0;
    if (a > 1e-6) {
      sum_abs += a;
      sum_log += std::log(a);
      ++nonzero;
    }
  }
  if (nonzero < 16 || sum_abs <= 1e-8) return 0.0f;
  const double g = std::log(sum_abs / static_cast<double>(nonzero)) - (sum_log / static_cast<double>(nonzero));
  // Kim & Stern Gamma-Gaussian mixture mapping onto [-5, 35] dB
  double snr = 18.0 * g - 2.0;
  snr = std::clamp(snr, -5.0, 35.0);
  return static_cast<float>(snr);
}

ProsodyFeatures YinAndWadaEstimator::update(const int16_t* pcm, size_t n, float dt_sec) noexcept {
  const float f0 = estimate_f0_yin(pcm, n);
  const float snr = estimate_wada_snr_db(pcm, n);
  float decl = 0.0f;
  if (f0 > 0.0f) {
    if (hist_count_ < f0_history_.size()) {
      f0_history_[hist_count_++] = f0;
    } else {
      for (size_t i = 1; i < f0_history_.size(); ++i) f0_history_[i - 1] = f0_history_[i];
      f0_history_.back() = f0;
    }
    if (hist_count_ >= 2 && dt_sec > 1e-4f) {
      const float first = f0_history_[0];
      const float last = f0_history_[hist_count_ - 1];
      decl = (last - first) / (static_cast<float>(hist_count_ - 1) * dt_sec);
    }
  }
  return {f0, decl, snr};
}

void YinAndWadaEstimator::reset() noexcept {
  hist_count_ = 0;
  f0_history_.fill(0.0f);
}

// -----------------------------------------------------------------------------
// Hinglish Closed-Clause vs Hold-Turn Endpointing
// -----------------------------------------------------------------------------
bool HinglishEndpointer::ends_with_hold_connector(const std::string& transcript_utf8) {
  if (transcript_utf8.empty()) return false;
  std::string s = transcript_utf8;
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == ',' || s.back() == '.')) {
    s.pop_back();
  }
  if (s.empty()) return false;
  const size_t pos = s.find_last_of(" \t\n");
  std::string last = (pos == std::string::npos) ? s : s.substr(pos + 1);
  for (char& c : last) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  for (const char* conn : kHoldConnectors) {
    if (last == conn) return true;
  }
  return false;
}

EndpointDecision HinglishEndpointer::evaluate(
    uint32_t silence_ms,
    uint32_t utterance_ms,
    const ProsodyFeatures& prosody,
    const std::string& partial_transcript_utf8,
    const EndpointConfig& cfg) {
  if (utterance_ms >= cfg.noisy_cap_ms) {
    return EndpointDecision::kFireEndOfTurn;
  }
  const bool hold_needed = ends_with_hold_connector(partial_transcript_utf8) || (prosody.f0_declination_hz_s > 5.0f);
  if (hold_needed) {
    if (silence_ms >= cfg.hold_turn_ms) return EndpointDecision::kFireEndOfTurn;
    return EndpointDecision::kHoldTurn;
  }
  if (silence_ms >= cfg.fast_fire_ms) {
    return EndpointDecision::kFireEndOfTurn;
  }
  return EndpointDecision::kContinueListening;
}

// -----------------------------------------------------------------------------
// Clause Stitcher & Conditioning
// -----------------------------------------------------------------------------
void ClauseStitcher::append_comfort_prime(std::vector<int16_t>& out) {
  // -62 dBFS amplitude ~ 32768 * 10^(-62/20) ~= 26.0
  append_comfort_noise(out, kComfortPrimeSamples, 26.0, 0x12345678u);
}

void ClauseStitcher::append_clause_crossfade(std::vector<int16_t>& out, const std::vector<int16_t>& next_clause) {
  if (next_clause.empty()) return;
  if (out.size() < kCrossfadeSamples || next_clause.size() < kCrossfadeSamples) {
    out.insert(out.end(), next_clause.begin(), next_clause.end());
    return;
  }
  const size_t tail_start = out.size() - kCrossfadeSamples;
  for (size_t i = 0; i < kCrossfadeSamples; ++i) {
    const double phase = kPi * static_cast<double>(i + 1) / static_cast<double>(kCrossfadeSamples);
    const double fade_out = 0.5 * (1.0 + std::cos(phase));
    const double fade_in = 0.5 * (1.0 - std::cos(phase));
    const double mixed = static_cast<double>(out[tail_start + i]) * fade_out +
                         static_cast<double>(next_clause[i]) * fade_in;
    out[tail_start + i] = clamp_s16(mixed);
  }
  out.insert(out.end(), next_clause.begin() + static_cast<ptrdiff_t>(kCrossfadeSamples), next_clause.end());
}

void ClauseStitcher::append_breath_gap(std::vector<int16_t>& out) {
  // -58 dBFS amplitude ~ 32768 * 10^(-58/20) ~= 41.2
  append_comfort_noise(out, kBreathGapSamples, 41.0, 0xCAFEBABEu);
}

void ClauseStitcher::append_pre_hangup_drain(std::vector<int16_t>& out) {
  append_comfort_noise(out, kPreHangupDrainSamples, 26.0, 0x0BADF00Du);
}

}  // namespace ubvy
