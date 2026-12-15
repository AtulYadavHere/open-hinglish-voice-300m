#pragma once

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ubvy/audio_dsp.hpp"
#include "ubvy/engines.hpp"
#include "ubvy/guardrails.hpp"
#include "ubvy/spsc_ring.hpp"
#include "ubvy/telemetry.hpp"
#include "ubvy/ubvy_c_api.h"

namespace ubvy {

// Fixed-capacity lock-free SPSC slot queue for passing Core 0 finalized speech turns to Core 1
// with zero dynamic allocation inside the Core 0 real-time audio loop.
template <size_t Slots = 4, size_t MaxSamples = 16000 * 6>
class PreallocatedTurnQueue {
public:
    struct TurnSlot {
        std::array<int16_t, MaxSamples> pcm{};
        size_t len = 0;
        size_t streamed_samples = 0;
        uint32_t turn_gen = 0;
        uint64_t turn_id = 0;
        int64_t t_speech_start_ns = 0;
        int64_t t_vad_eou_ns = 0;
        float wada_snr_db = 20.0f;
        float yin_f0_hz = 0.0f;
    };

    TurnSlot* acquire_write_slot() noexcept {
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t nxt = (h + 1) % Slots;
        if (nxt == tail_.load(std::memory_order_acquire)) return nullptr;
        return &slots_[h];
    }

    void commit_write() noexcept {
        const size_t h = head_.load(std::memory_order_relaxed);
        head_.store((h + 1) % Slots, std::memory_order_release);
    }

    const TurnSlot* acquire_read_slot() const noexcept {
        const size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return nullptr;
        return &slots_[t];
    }

    void commit_read() noexcept {
        const size_t t = tail_.load(std::memory_order_relaxed);
        tail_.store((t + 1) % Slots, std::memory_order_release);
    }

private:
    alignas(64) std::array<TurnSlot, Slots> slots_{};
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
};

class UbvyRuntimeEngine {
public:
    UbvyRuntimeEngine(const ubvy_runtime_config_t& cfg,
                      std::unique_ptr<ISttEngine> stt = nullptr,
                      std::unique_ptr<ILlmEngine> llm = nullptr,
                      std::unique_ptr<ITtsEngine> tts = nullptr);
    ~UbvyRuntimeEngine();

    bool initialize();
    bool load_facts_json(const std::string& facts_json_path);
    void set_system_prompt(const std::string& prompt);
    std::string system_prompt() const;

    struct UiSnapshot {
        ubvy_turn_telemetry_t telemetry{};
        bool has_telemetry = false;
        std::string last_user_text;
        std::string last_ai_text;
        std::string state = "idle";
    };
    UiSnapshot ui_snapshot() const;

    bool start();
    void stop();

    size_t push_rx_pcm(const int16_t* samples, size_t n);
    size_t pop_tx_pcm(int16_t* out, size_t max_samples);
    int64_t request_barge_in();
    int64_t interrupt_turn();
    void set_audio_policy(bool half_duplex_speakerphone, bool allow_voice_barge_in) noexcept;
    void set_speaker_hw_active(bool active) noexcept;
    uint64_t current_turn_id() const noexcept { return turn_id_.load(std::memory_order_acquire); }
    bool is_telecaller_llm() const noexcept { return llm_ ? llm_->is_telecaller_model() : true; }
    bool poll_telemetry(ubvy_turn_telemetry_t& out);

    size_t tx_available() const noexcept { return tx_ring_.available_read(); }
    int32_t last_barge_in_overlap_count() const noexcept {
        return overlap_violations_.load(std::memory_order_relaxed);
    }
    ISttEngine* stt_engine() noexcept { return stt_.get(); }
    ILlmEngine* llm_engine() noexcept { return llm_.get(); }
    ITtsEngine* tts_engine() noexcept { return tts_.get(); }
    const GuardrailsBundle& guardrails() const noexcept { return guardrails_; }
    std::string facts_header() const { return build_facts_header(); }

private:
    void audio_rx_loop();
    void ai_worker_loop();
    bool is_mic_gated() const noexcept;
    void drain_rx_and_turn_queues() noexcept;
    std::string build_facts_header() const;
    std::string build_turn_prompt(const std::string& caller_text) const;

    ubvy_runtime_config_t cfg_{};
    std::string guardrails_json_path_;
    std::string facts_json_path_;
    std::string gbnf_path_;
    std::string telemetry_jsonl_path_;

    GuardrailsBundle guardrails_;
    std::unique_ptr<ISttEngine> stt_;
    std::unique_ptr<ILlmEngine> llm_;
    std::unique_ptr<ITtsEngine> tts_;

    RxRingBuffer rx_ring_;
    TxRingBuffer tx_ring_;
    PreallocatedTurnQueue<4, 16000 * 6> turn_queue_;

    struct RollingSttSlot {
        std::array<int16_t, 24000> pcm{};
        size_t len = 0;
        uint32_t turn_gen = 0;
        bool is_speculative = false;
    };

    template <size_t Slots = 8>
    class RollingSttQueue {
    public:
        RollingSttSlot* acquire_write_slot() noexcept {
            const size_t h = head_.load(std::memory_order_relaxed);
            const size_t nxt = (h + 1) % Slots;
            if (nxt == tail_.load(std::memory_order_acquire)) return nullptr;
            return &slots_[h];
        }
        void commit_write() noexcept {
            const size_t h = head_.load(std::memory_order_relaxed);
            head_.store((h + 1) % Slots, std::memory_order_release);
        }
        const RollingSttSlot* acquire_read_slot() const noexcept {
            const size_t t = tail_.load(std::memory_order_relaxed);
            if (t == head_.load(std::memory_order_acquire)) return nullptr;
            return &slots_[t];
        }
        void commit_read() noexcept {
            const size_t t = tail_.load(std::memory_order_relaxed);
            tail_.store((t + 1) % Slots, std::memory_order_release);
        }

    private:
        alignas(64) std::array<RollingSttSlot, Slots> slots_{};
        alignas(64) std::atomic<size_t> head_{0};
        alignas(64) std::atomic<size_t> tail_{0};
    };

    RollingSttQueue<8> rolling_queue_;
    std::atomic<uint32_t> active_turn_gen_{0};
    std::atomic<uint64_t> turn_id_{0};

    SileroVadV6 vad_;
    YinAndWadaEstimator yin_wada_;
    HinglishEndpointer endpointer_;
    ClauseStitcher stitcher_;
    MonotonicTelemetryRing telemetry_;

    std::atomic<bool> initialized_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> ai_speaking_{false};
    std::atomic<bool> barge_in_requested_{false};
    std::atomic<bool> llm_active_{false};
    std::atomic<bool> tts_active_{false};
    std::atomic<bool> half_duplex_speakerphone_{false};
    std::atomic<bool> allow_voice_barge_in_{false};
    std::atomic<bool> speaker_hw_active_{false};
    std::atomic<bool> vad_reset_requested_{false};
    std::atomic<int32_t> overlap_violations_{0};

    std::atomic<int64_t> last_bargein_detect_ns_{0};
    std::atomic<int64_t> last_tx_flush_done_ns_{0};

    std::vector<std::string> caller_history_;
    std::deque<ChatTurn> chat_history_;
    std::vector<int16_t> fade_scratch_;
    mutable std::mutex ui_state_mu_;
    std::string custom_system_prompt_;
    std::string last_user_text_;
    std::string last_ai_text_;
    ubvy_turn_telemetry_t latest_ui_tel_{};
    bool has_ui_tel_ = false;
    std::atomic<int> runtime_state_{0};  // 0=idle, 1=listening, 2=thinking, 3=speaking, 4=cooldown

    std::thread core0_thread_;
    std::thread core1_thread_;
};

}  // namespace ubvy
