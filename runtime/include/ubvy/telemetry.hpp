#ifndef UBVY_TELEMETRY_HPP
#define UBVY_TELEMETRY_HPP

#include "ubvy/ubvy_c_api.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <cstdint>

namespace ubvy {

inline int64_t monotonic_now_ns() noexcept {
#if defined(_WIN32)
  struct timespec ts {};
  timespec_get(&ts, TIME_UTC);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
#else
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
#endif
}

// Fixed pre-allocated waterfall telemetry ring (zero heap allocation in hot paths).
class MonotonicTelemetryRing {
 public:
  static constexpr size_t kSlots = 256;

  void record(const ubvy_turn_telemetry_t& rec) noexcept {
    const size_t idx = write_seq_.fetch_add(1, std::memory_order_relaxed) % kSlots;
    slots_[idx] = rec;
    latest_ready_.store(1, std::memory_order_release);
  }

  bool poll_latest(ubvy_turn_telemetry_t* out) noexcept {
    if (!out) return false;
    const size_t w = write_seq_.load(std::memory_order_acquire);
    if (w == read_seq_) return false;
    *out = slots_[(w - 1) % kSlots];
    read_seq_ = w;
    return true;
  }

  static bool write_jsonl_line(std::FILE* fp, const ubvy_turn_telemetry_t& t) noexcept {
    if (!fp) return false;
    const double ttfa_ms =
        (t.t_tx_audio_played_ns > t.t_vad_eou_ns && t.t_vad_eou_ns > 0)
            ? static_cast<double>(t.t_tx_audio_played_ns - t.t_vad_eou_ns) / 1e6
            : 0.0;
    const double barge_ms =
        (t.t_tx_flush_done_ns > t.t_bargein_detect_ns && t.t_bargein_detect_ns > 0)
            ? static_cast<double>(t.t_tx_flush_done_ns - t.t_bargein_detect_ns) / 1e6
            : 0.0;
    return std::fprintf(
               fp,
               "{\"t_speech_start_ns\":%lld,\"t_vad_eou_ns\":%lld,\"t_stt_done_ns\":%lld,"
               "\"t_llm_first_tok_ns\":%lld,\"t_tts_first_chunk_ns\":%lld,\"t_tx_audio_played_ns\":%lld,"
               "\"t_bargein_detect_ns\":%lld,\"t_tx_flush_done_ns\":%lld,"
               "\"ttfa_ms\":%.3f,\"bargein_flush_ms\":%.3f,\"llm_tts_overlap_count\":%u,"
               "\"dnc_interlock_fired\":%u,\"guardrail4_blocked\":%u,\"wada_snr_db\":%.2f,\"yin_f0_hz\":%.2f}\n",
               static_cast<long long>(t.t_speech_start_ns),
               static_cast<long long>(t.t_vad_eou_ns),
               static_cast<long long>(t.t_stt_done_ns),
               static_cast<long long>(t.t_llm_first_tok_ns),
               static_cast<long long>(t.t_tts_first_chunk_ns),
               static_cast<long long>(t.t_tx_audio_played_ns),
               static_cast<long long>(t.t_bargein_detect_ns),
               static_cast<long long>(t.t_tx_flush_done_ns),
               ttfa_ms,
               barge_ms,
               static_cast<unsigned>(t.llm_tts_overlap_count),
               static_cast<unsigned>(t.dnc_interlock_fired),
               static_cast<unsigned>(t.guardrail4_blocked),
               static_cast<double>(t.wada_snr_db),
               static_cast<double>(t.yin_f0_hz)) > 0;
  }

 private:
  std::array<ubvy_turn_telemetry_t, kSlots> slots_{};
  std::atomic<size_t> write_seq_{0};
  std::atomic<uint8_t> latest_ready_{0};
  size_t read_seq_{0};
};

}  // namespace ubvy

#endif  // UBVY_TELEMETRY_HPP
