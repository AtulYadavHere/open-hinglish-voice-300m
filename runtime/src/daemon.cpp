#include "ubvy/daemon.hpp"
#include "ubvy/hindi_itn.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#ifdef __ANDROID__
#include <android/log.h>
#define UBVY_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "UbvyVoiceJni", __VA_ARGS__)
#define UBVY_TURN_LOG(...) __android_log_print(ANDROID_LOG_INFO, "UBVY_TURN", __VA_ARGS__)
#else
#define UBVY_LOGI(...) ((void)0)
#define UBVY_TURN_LOG(...) ((void)0)
#endif

namespace ubvy {

namespace {

bool is_terminal_action(const std::string& action) noexcept {
    return action == "DNC" || action == "HANGUP" || action == "WRONG_NUM" ||
           action == "BOOK_DEMO" || action == "CALLBACK_AM" || action == "CALLBACK_PM" ||
           action == "SEND_WA" || action == "ESCALATE_HUMAN";
}

}  // namespace

UbvyRuntimeEngine::UbvyRuntimeEngine(const ubvy_runtime_config_t& cfg,
                                     std::unique_ptr<ISttEngine> stt,
                                     std::unique_ptr<ILlmEngine> llm,
                                     std::unique_ptr<ITtsEngine> tts)
    : cfg_(cfg),
      stt_(std::move(stt)),
      llm_(std::move(llm)),
      tts_(std::move(tts)),
      fade_scratch_(kBargeInFadeSamples, 0) {
    if (cfg.guardrails_json_path) guardrails_json_path_ = cfg.guardrails_json_path;
    if (cfg.facts_json_path) facts_json_path_ = cfg.facts_json_path;
    if (cfg.gbnf_path) gbnf_path_ = cfg.gbnf_path;
    if (cfg.telemetry_jsonl_path) telemetry_jsonl_path_ = cfg.telemetry_jsonl_path;
}

UbvyRuntimeEngine::~UbvyRuntimeEngine() {
    stop();
}

bool UbvyRuntimeEngine::initialize() {
    UBVY_LOGI("initialize: loading guardrails...");
    std::string err;
    if (!guardrails_.load_all(guardrails_json_path_, gbnf_path_, facts_json_path_, err)) {
        UBVY_LOGI("initialize: guardrails failed: %s", err.c_str());
        return false;
    }

    if (!vad_.load("")) return false;
    vad_.configure(
        cfg_.vad_threshold > 0.0f ? cfg_.vad_threshold : 0.45f,
        cfg_.vad_min_rms > 0.0f ? cfg_.vad_min_rms : 0.0f);
    half_duplex_speakerphone_.store(cfg_.half_duplex_speakerphone != 0, std::memory_order_release);
    allow_voice_barge_in_.store(cfg_.allow_voice_barge_in != 0, std::memory_order_release);

    if (!stt_) {
        if (cfg_.use_mock_engines) stt_ = std::make_unique<MockSttEngine>();
        else stt_ = std::make_unique<CactusNeedleSttAdapter>();
    }
    if (!llm_) {
        if (cfg_.use_mock_engines) llm_ = std::make_unique<MockLlmEngine>();
        else llm_ = std::make_unique<LlamaCppLlmAdapter>();
    }
    if (!tts_) {
        if (cfg_.use_mock_engines) tts_ = std::make_unique<MockTtsEngine>();
        else if (cfg_.use_legacy_matcha_tts) tts_ = std::make_unique<MatchaVocosOrtAdapter>();
        else tts_ = std::make_unique<PhononTtsAdapter>();
    }

    SttConfig stt_cfg;
    if (cfg_.stt_cact_path && cfg_.stt_cact_path[0] != '\0') {
        stt_cfg.model_path = cfg_.stt_cact_path;
    }
    stt_cfg.sample_rate_hz = cfg_.sample_rate_hz > 0 ? cfg_.sample_rate_hz : kSampleRateHz;
    stt_cfg.pre_roll_ms = 200;
    stt_cfg.trailing_pad_ms = 250;
    stt_cfg.keywords.push_back(guardrails_.pre_tts.fact_pack().business_name);
    for (const auto& kv : guardrails_.pre_tts.fact_pack().slots) {
        stt_cfg.keywords.push_back(kv.first);
    }
    UBVY_LOGI("initialize: loading STT %s ...", stt_cfg.model_path.c_str());
    if (!stt_->load(stt_cfg)) {
        UBVY_LOGI("initialize: STT load failed");
        return false;
    }

    LlmConfig llm_cfg;
    if (cfg_.llm_gguf_path && cfg_.llm_gguf_path[0] != '\0') {
        llm_cfg.gguf_path = cfg_.llm_gguf_path;
    }
    llm_cfg.n_ctx = 512;
    llm_cfg.n_threads = cfg_.max_threads_ai > 0 ? static_cast<int>(cfg_.max_threads_ai) : 2;
    llm_cfg.kv_cache_q8_0 = true;
    llm_cfg.enable_ngram_simple = (cfg_.enable_ngram_simple != 0);
    UBVY_LOGI("initialize: loading LLM %s ...", llm_cfg.gguf_path.c_str());
    if (!llm_->load(llm_cfg, guardrails_)) {
        UBVY_LOGI("initialize: LLM load failed");
        return false;
    }
    UBVY_LOGI("initialize: LLM loaded (telecaller_model=%d)...", llm_->is_telecaller_model() ? 1 : 0);
    if (llm_->is_telecaller_model()) {
        UBVY_LOGI("initialize: snapshotting facts prefix...");
        llm_->snapshot_facts_prefix(build_facts_header());
    }

    TtsConfig tts_cfg;
    if (cfg_.matcha_onnx_path && cfg_.matcha_onnx_path[0] != '\0') {
        tts_cfg.matcha_onnx_path = cfg_.matcha_onnx_path;
    }
    if (cfg_.vocos_onnx_path && cfg_.vocos_onnx_path[0] != '\0') {
        tts_cfg.vocos_onnx_path = cfg_.vocos_onnx_path;
    }
    if (cfg_.matcha_vocab_path && cfg_.matcha_vocab_path[0] != '\0') {
        tts_cfg.vocab_json_path = cfg_.matcha_vocab_path;
    }
    if (cfg_.hinglish_lexicon_path && cfg_.hinglish_lexicon_path[0] != '\0') {
        tts_cfg.lexicon_json_path = cfg_.hinglish_lexicon_path;
    }
    tts_cfg.euler_steps = 4;
    tts_cfg.sample_rate_hz = kSampleRateHz;
    tts_cfg.slaney_mel = true;
    tts_cfg.disable_cpu_mem_arena = true;
    tts_cfg.disable_mem_pattern = true;
    tts_cfg.ort_sequential = true;
    tts_cfg.intra_op_num_threads = cfg_.max_threads_ai > 0 ? static_cast<int>(cfg_.max_threads_ai) : 2;
    tts_cfg.inter_op_num_threads = 1;
    if (cfg_.phonon_model_dir && cfg_.phonon_model_dir[0] != '\0') {
        tts_cfg.phonon_model_dir = cfg_.phonon_model_dir;
    }
    if (cfg_.phonon_voice && cfg_.phonon_voice[0] != '\0') {
        tts_cfg.phonon_voice = cfg_.phonon_voice;
    }
    if (cfg_.ptts_ffi_lib_path && cfg_.ptts_ffi_lib_path[0] != '\0') {
        tts_cfg.ptts_ffi_lib_path = cfg_.ptts_ffi_lib_path;
    }
    if (cfg_.ptts_cli_bin_path && cfg_.ptts_cli_bin_path[0] != '\0') {
        tts_cfg.ptts_cli_bin_path = cfg_.ptts_cli_bin_path;
    }
    if (cfg_.phonon_quant && cfg_.phonon_quant[0] != '\0') {
        tts_cfg.phonon_quant = cfg_.phonon_quant;
    }
    tts_cfg.rayon_num_threads = cfg_.max_threads_ai > 0 ? static_cast<int>(cfg_.max_threads_ai) : 2;
    UBVY_LOGI("initialize: loading Phonon TTS %s (quant=%s, voice=%s)...",
              tts_cfg.phonon_model_dir.c_str(), tts_cfg.phonon_quant.c_str(), tts_cfg.phonon_voice.c_str());
    if (!tts_->load(tts_cfg)) {
        UBVY_LOGI("initialize: TTS load failed");
        return false;
    }
    UBVY_LOGI("initialize: all 3 models loaded!");

    initialized_.store(true, std::memory_order_release);
    return true;
}

bool UbvyRuntimeEngine::load_facts_json(const std::string& facts_json_path) {
    FactPackData pack;
    std::string err;
    if (!load_fact_pack_file(facts_json_path, pack, err)) return false;
    facts_json_path_ = facts_json_path;
    guardrails_.pre_tts.set_fact_pack(pack);
    std::vector<std::string> kws = {pack.business_name, pack.vertical};
    for (const auto& kv : pack.slots) kws.push_back(kv.first);
    if (stt_) stt_->set_keywords(kws);
    {
        std::lock_guard<std::mutex> lk(ui_state_mu_);
        chat_history_.clear();
    }
    caller_history_.clear();
    if (llm_ && llm_->is_telecaller_model()) llm_->snapshot_facts_prefix(build_facts_header());
    return true;
}

void UbvyRuntimeEngine::set_system_prompt(const std::string& prompt) {
    {
        std::lock_guard<std::mutex> lk(ui_state_mu_);
        custom_system_prompt_ = prompt;
        chat_history_.clear();
    }
    caller_history_.clear();
    if (llm_ && llm_->is_loaded() && llm_->is_telecaller_model()) {
        llm_->snapshot_facts_prefix(build_facts_header());
    }
}

std::string UbvyRuntimeEngine::system_prompt() const {
    std::lock_guard<std::mutex> lk(ui_state_mu_);
    return custom_system_prompt_;
}

UbvyRuntimeEngine::UiSnapshot UbvyRuntimeEngine::ui_snapshot() const {
    UiSnapshot s;
    const int st = runtime_state_.load(std::memory_order_acquire);
    switch (st) {
        case 1: s.state = "listening"; break;
        case 2: s.state = "thinking"; break;
        case 3: s.state = "speaking"; break;
        case 4: s.state = "cooldown"; break;
        default: s.state = "idle"; break;
    }
    std::lock_guard<std::mutex> lk(ui_state_mu_);
    s.last_user_text = last_user_text_;
    s.last_ai_text = last_ai_text_;
    s.telemetry = latest_ui_tel_;
    s.has_telemetry = has_ui_tel_;
    return s;
}

std::string UbvyRuntimeEngine::build_facts_header() const {
    {
        std::lock_guard<std::mutex> lk(ui_state_mu_);
        if (!custom_system_prompt_.empty()) {
            return custom_system_prompt_;
        }
    }
    const auto& p = guardrails_.pre_tts.fact_pack();
    std::ostringstream oss;
    oss << "[FACTS: biz=" << p.business_name << " | vertical=" << p.vertical;
    for (const auto& kv : p.slots) {
        oss << " | " << kv.first << "=" << kv.second;
    }
    oss << "]";
    return oss.str();
}

std::string UbvyRuntimeEngine::build_turn_prompt(const std::string& caller_text) const {
    std::string stage = "PITCH";
    std::deque<ChatTurn> hist_copy;
    {
        std::lock_guard<std::mutex> lk(ui_state_mu_);
        hist_copy = chat_history_;
    }
    if (hist_copy.empty()) {
        stage = "OPEN";
    }
    std::ostringstream oss;
    oss << "<bos><start_of_turn>user\n" << build_facts_header();
    if (!hist_copy.empty()) {
        const auto& last = hist_copy.back();
        if (!last.user.empty() && !last.assistant.empty()) {
            oss << " [PREV_CALLER: " << last.user.substr(0, 80) << " | PREV_AGENT: " << last.assistant.substr(0, 100) << "]";
        }
    }
    oss << " [STAGE: " << stage << "] [CALLER|EMOTION=neutral] " << caller_text
        << "<end_of_turn>\n<start_of_turn>model\n";
    return oss.str();
}

bool UbvyRuntimeEngine::start() {
    if (!initialized_.load(std::memory_order_acquire)) {
        if (!initialize()) return false;
    }
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) return true;

    {
        std::lock_guard<std::mutex> lk(ui_state_mu_);
        chat_history_.clear();
    }
    caller_history_.clear();
    barge_in_requested_.store(false, std::memory_order_release);
    speaker_hw_active_.store(false, std::memory_order_release);
    vad_reset_requested_.store(true, std::memory_order_release);
    drain_rx_and_turn_queues();
    if (llm_) llm_->reset_transient_kv();

    runtime_state_.store(1, std::memory_order_release);
    core0_thread_ = std::thread([this]() { audio_rx_loop(); });
    core1_thread_ = std::thread([this]() { ai_worker_loop(); });
    return true;
}

void UbvyRuntimeEngine::stop() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false)) return;
    turn_id_.fetch_add(1, std::memory_order_acq_rel);
    barge_in_requested_.store(true, std::memory_order_release);
    runtime_state_.store(0, std::memory_order_release);
    if (core0_thread_.joinable()) core0_thread_.join();
    if (core1_thread_.joinable()) core1_thread_.join();
    drain_rx_and_turn_queues();
    if (llm_) llm_->reset_transient_kv();
}

bool UbvyRuntimeEngine::is_mic_gated() const noexcept {
    if (!half_duplex_speakerphone_.load(std::memory_order_acquire) ||
        allow_voice_barge_in_.load(std::memory_order_acquire)) {
        return false;
    }
    const int st = runtime_state_.load(std::memory_order_acquire);
    return (st != 1) || speaker_hw_active_.load(std::memory_order_acquire) ||
           ai_speaking_.load(std::memory_order_acquire) ||
           (tx_ring_.available_read() > 0);
}

void UbvyRuntimeEngine::drain_rx_and_turn_queues() noexcept {
    std::array<int16_t, 512> discard{};
    while (rx_ring_.available_read() > 0) {
        if (rx_ring_.pop(discard.data(), discard.size()) == 0) break;
    }
    while (turn_queue_.acquire_read_slot() != nullptr) {
        turn_queue_.commit_read();
    }
    while (rolling_queue_.acquire_read_slot() != nullptr) {
        rolling_queue_.commit_read();
    }
}

void UbvyRuntimeEngine::set_audio_policy(bool half_duplex_speakerphone, bool allow_voice_barge_in) noexcept {
    half_duplex_speakerphone_.store(half_duplex_speakerphone, std::memory_order_release);
    allow_voice_barge_in_.store(allow_voice_barge_in, std::memory_order_release);
    vad_reset_requested_.store(true, std::memory_order_release);
}

void UbvyRuntimeEngine::set_speaker_hw_active(bool active) noexcept {
    speaker_hw_active_.store(active, std::memory_order_release);
}

size_t UbvyRuntimeEngine::push_rx_pcm(const int16_t* samples, size_t n) {
    if (!running_.load(std::memory_order_acquire)) return 0;
    if (is_mic_gated()) {
        vad_reset_requested_.store(true, std::memory_order_release);
        return 0;
    }
    return rx_ring_.push(samples, n);
}

size_t UbvyRuntimeEngine::pop_tx_pcm(int16_t* out, size_t max_samples) {
    return tx_ring_.pop(out, max_samples);
}

int64_t UbvyRuntimeEngine::interrupt_turn() {
    const int64_t t_detect = monotonic_now_ns();
    last_bargein_detect_ns_.store(t_detect, std::memory_order_release);
    turn_id_.fetch_add(1, std::memory_order_acq_rel);
    barge_in_requested_.store(true, std::memory_order_release);
    tx_ring_.barge_in_fade_and_flush(fade_scratch_.data(), kBargeInFadeSamples);
    const int64_t t_flush = monotonic_now_ns();
    last_tx_flush_done_ns_.store(t_flush, std::memory_order_release);
    ai_speaking_.store(false, std::memory_order_release);
    speaker_hw_active_.store(false, std::memory_order_release);
    vad_reset_requested_.store(true, std::memory_order_release);
    std::array<int16_t, 512> discard{};
    while (rx_ring_.available_read() > 0) {
        if (rx_ring_.pop(discard.data(), discard.size()) == 0) break;
    }
    while (turn_queue_.acquire_read_slot() != nullptr) {
        turn_queue_.commit_read();
    }
    while (rolling_queue_.acquire_read_slot() != nullptr) {
        rolling_queue_.commit_read();
    }
    return t_flush - t_detect;
}

int64_t UbvyRuntimeEngine::request_barge_in() {
    return interrupt_turn();
}

bool UbvyRuntimeEngine::poll_telemetry(ubvy_turn_telemetry_t& out) {
    return telemetry_.poll_latest(&out);
}

void UbvyRuntimeEngine::audio_rx_loop() {
    constexpr size_t kFrameSamples = 512;  // 32 ms @ 16 kHz (Silero v6 native window)
    constexpr uint32_t kFrameMs = 32;
    std::array<int16_t, kFrameSamples> frame{};
    std::array<int16_t, 16000 * 6> active_utt{};
    size_t utt_len = 0;
    size_t speech_end_samples = 0;
    size_t stream_sent_samples = 0;
    uint32_t cur_turn_gen = 0;
    uint32_t utterance_ms = 0;
    uint32_t speech_active_ms = 0;
    uint32_t silence_ms = 0;
    int64_t utt_start_ns = 0;
    bool in_utt = false;
    bool spec_150ms_sent = false;
    int consecutive_barge_speech = 0;
    std::array<int16_t, YinAndWadaEstimator::kRequiredSamples> yin_win{};
    size_t yin_fill = 0;

    auto reset_utterance_state = [&]() {
        in_utt = false;
        utt_len = 0;
        speech_end_samples = 0;
        stream_sent_samples = 0;
        spec_150ms_sent = false;
        utterance_ms = 0;
        speech_active_ms = 0;
        silence_ms = 0;
        consecutive_barge_speech = 0;
        yin_fill = 0;
        yin_wada_.reset();
        vad_.reset_state();
    };

    while (running_.load(std::memory_order_acquire)) {
        if (is_mic_gated()) {
            while (rx_ring_.available_read() > 0) {
                if (rx_ring_.pop(frame.data(), kFrameSamples) == 0) break;
            }
            reset_utterance_state();
            vad_reset_requested_.store(false, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (vad_reset_requested_.exchange(false, std::memory_order_acq_rel)) {
            reset_utterance_state();
        }
        if (rx_ring_.available_read() < kFrameSamples) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        const size_t got = rx_ring_.pop(frame.data(), kFrameSamples);
        if (got < kFrameSamples) {
            continue;
        }
        if (is_mic_gated()) {
            reset_utterance_state();
            continue;
        }

        // Maintain contiguous 522-sample window for YIN F0 (W=256 + tau_max=266).
        if (yin_fill + kFrameSamples <= yin_win.size()) {
            std::memcpy(yin_win.data() + yin_fill, frame.data(), kFrameSamples * sizeof(int16_t));
            yin_fill += kFrameSamples;
        } else {
            const size_t keep = yin_win.size() - kFrameSamples;
            std::memmove(yin_win.data(), yin_win.data() + (yin_fill - keep), keep * sizeof(int16_t));
            std::memcpy(yin_win.data() + keep, frame.data(), kFrameSamples * sizeof(int16_t));
            yin_fill = yin_win.size();
        }

        const auto vad_res = vad_.process_frame_512(frame.data());
        const ProsodyFeatures prosody = yin_wada_.update(
            yin_win.data(), yin_fill, static_cast<float>(kFrameMs) / 1000.0f);

        // Automatic voice barge-in ONLY when half-duplex speakerphone gate is disabled (headphones / desktop).
        const bool voice_barge_allowed =
            !half_duplex_speakerphone_.load(std::memory_order_acquire) ||
            allow_voice_barge_in_.load(std::memory_order_acquire);
        if (voice_barge_allowed && vad_res.is_speech &&
            (ai_speaking_.load(std::memory_order_acquire) || tx_ring_.available_read() > 0)) {
            ++consecutive_barge_speech;
            if (consecutive_barge_speech >= 2) {
                request_barge_in();
                consecutive_barge_speech = 0;
            }
        } else {
            consecutive_barge_speech = 0;
        }

        if (vad_res.is_speech && !in_utt) {
            in_utt = true;
            utt_len = 0;
            speech_end_samples = 0;
            stream_sent_samples = 0;
            spec_150ms_sent = false;
            cur_turn_gen = active_turn_gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
            utterance_ms = 0;
            speech_active_ms = 0;
            silence_ms = 0;
            utt_start_ns = monotonic_now_ns();
        }

        if (in_utt) {
            const size_t avail = active_utt.size() - utt_len;
            const size_t copy_n = std::min(avail, kFrameSamples);
            if (copy_n > 0) {
                std::memcpy(active_utt.data() + utt_len, frame.data(), copy_n * sizeof(int16_t));
                utt_len += copy_n;
            }
            utterance_ms += kFrameMs;
            if (vad_res.is_speech) speech_active_ms += kFrameMs;
            silence_ms = vad_res.is_speech ? 0 : (silence_ms + kFrameMs);
            if (vad_res.is_speech) {
                speech_end_samples = utt_len;
                spec_150ms_sent = false;
            }

            if (cfg_.disable_speculative_rolling_stt == 0) {
                auto push_rolling_slice = [&](size_t from, size_t to, bool speculative) {
                    while (from < to) {
                        auto* rslot = rolling_queue_.acquire_write_slot();
                        if (!rslot) break;
                        const size_t n_take = std::min(to - from, rslot->pcm.size());
                        std::memcpy(rslot->pcm.data(), active_utt.data() + from, n_take * sizeof(int16_t));
                        rslot->len = n_take;
                        rslot->turn_gen = cur_turn_gen;
                        rslot->is_speculative = speculative && (from + n_take >= to);
                        rolling_queue_.commit_write();
                        from += n_take;
                    }
                    return from;
                };

                // Overlapped rolling STT every 1.0 s once speech reaches 1.0 s (desktop low-latency mode).
                constexpr size_t kRollingStartSamples = 16000;
                constexpr size_t kRollingStepSamples = 16000;
                if (utt_len >= kRollingStartSamples && (utt_len - stream_sent_samples) >= kRollingStepSamples) {
                    stream_sent_samples = push_rolling_slice(stream_sent_samples, utt_len, false);
                }

                // Early-silence 150 ms speculative STT + LLM KV prefill overlap before VAD EOU settles.
                if (silence_ms >= 150 && !spec_150ms_sent && utt_len >= 5120) {
                    if (utt_len > stream_sent_samples) {
                        stream_sent_samples = push_rolling_slice(stream_sent_samples, utt_len, true);
                    } else if (auto* rslot = rolling_queue_.acquire_write_slot()) {
                        const size_t pad_n = 1600;
                        std::memset(rslot->pcm.data(), 0, pad_n * sizeof(int16_t));
                        rslot->len = pad_n;
                        rslot->turn_gen = cur_turn_gen;
                        rslot->is_speculative = true;
                        rolling_queue_.commit_write();
                    }
                    spec_150ms_sent = true;
                }
            }

            EndpointConfig ep_cfg{};
            if (cfg_.eou_silence_ms > 0) {
                ep_cfg.fast_fire_ms = cfg_.eou_silence_ms;
                ep_cfg.hold_turn_ms = std::max(cfg_.eou_silence_ms + 450u, 1000u);
            }
            const auto ep = HinglishEndpointer::evaluate(silence_ms, utterance_ms, prosody, "", ep_cfg);
            if (ep == EndpointDecision::kFireEndOfTurn) {
                const bool enough_speech = (cfg_.min_speech_ms == 0) || (speech_active_ms >= cfg_.min_speech_ms);
                if (enough_speech && utt_len > 0) {
                    auto* slot = turn_queue_.acquire_write_slot();
                    if (slot) {
                        const size_t active_end = std::max(stream_sent_samples, speech_end_samples);
                        const size_t final_n = std::min(active_end > 0 ? active_end : utt_len, slot->pcm.size());
                        std::memcpy(slot->pcm.data(), active_utt.data(), final_n * sizeof(int16_t));
                        slot->len = final_n;
                        slot->streamed_samples = std::min(stream_sent_samples, final_n);
                        slot->turn_gen = cur_turn_gen;
                        slot->turn_id = turn_id_.fetch_add(1, std::memory_order_acq_rel) + 1;
                        slot->t_speech_start_ns = utt_start_ns;
                        slot->t_vad_eou_ns = monotonic_now_ns();
                        slot->wada_snr_db = prosody.wada_snr_db;
                        slot->yin_f0_hz = prosody.f0_hz;
                        turn_queue_.commit_write();
                    }
                }
                reset_utterance_state();
            }
        }
    }
}

void UbvyRuntimeEngine::ai_worker_loop() {
    std::FILE* tel_fp = nullptr;
    if (!telemetry_jsonl_path_.empty()) {
        tel_fp = std::fopen(telemetry_jsonl_path_.c_str(), "a");
    }

    uint32_t worker_turn_gen = 0;
    bool worker_stream_started = false;
    std::string worker_spec_text;

    auto drain_rolling = [&](uint32_t only_turn_gen) {
        while (const auto* rslot = rolling_queue_.acquire_read_slot()) {
            const uint32_t rgen = rslot->turn_gen;
            if (only_turn_gen != 0 && rgen != only_turn_gen) {
                rolling_queue_.commit_read();
                continue;
            }
            std::vector<int16_t> chunk(rslot->pcm.begin(), rslot->pcm.begin() + rslot->len);
            const bool is_spec = rslot->is_speculative;
            rolling_queue_.commit_read();

            if (!stt_->supports_streaming() || chunk.empty()) continue;
            if (rgen != worker_turn_gen) {
                stt_->reset_stream();
                worker_turn_gen = rgen;
                worker_stream_started = false;
                worker_spec_text.clear();
            }
            std::string committed, pending;
            if (stt_->feed_stream_chunk(chunk.data(), chunk.size(), kSampleRateHz, committed, pending)) {
                worker_stream_started = true;
                std::string partial = committed;
                if (!pending.empty()) {
                    if (!partial.empty() && partial.back() != ' ' && pending.front() != ' ') partial.push_back(' ');
                    partial += pending;
                }
                partial = normalize_itn(sanitize_stt_transcript(partial));
                if (is_spec && !partial.empty() && partial != worker_spec_text &&
                    !guardrails_.dnc.detect(partial).triggered) {
                    if (llm_->begin_speculative_prefill("[STAGE: PITCH] [CALLER|EMOTION=neutral] " + partial)) {
                        worker_spec_text = partial;
                    }
                }
            }
        }
    };

    while (running_.load(std::memory_order_acquire)) {
        drain_rolling(0);
        const auto* slot = turn_queue_.acquire_read_slot();
        if (!slot) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        std::vector<int16_t> pcm(slot->pcm.begin(), slot->pcm.begin() + slot->len);
        const size_t streamed_samples = slot->streamed_samples;
        const uint32_t slot_turn_gen = slot->turn_gen;
        const uint64_t slot_turn_id = slot->turn_id;
        ubvy_turn_telemetry_t tel{};
        tel.t_speech_start_ns = slot->t_speech_start_ns;
        tel.t_vad_eou_ns = slot->t_vad_eou_ns;
        tel.wada_snr_db = slot->wada_snr_db;
        tel.yin_f0_hz = slot->yin_f0_hz;
        turn_queue_.commit_read();

        if (slot_turn_id != turn_id_.load(std::memory_order_acquire)) {
            continue;
        }
        barge_in_requested_.store(false, std::memory_order_release);

        auto is_turn_cancelled = [&]() -> bool {
            return !running_.load(std::memory_order_acquire) ||
                   barge_in_requested_.load(std::memory_order_acquire) ||
                   (turn_id_.load(std::memory_order_acquire) != slot_turn_id);
        };
        auto finish_to_listening = [&](bool do_cooldown) {
            ai_speaking_.store(false, std::memory_order_release);
            tts_active_.store(false, std::memory_order_release);
            llm_active_.store(false, std::memory_order_release);
            const uint32_t cooldown_ms = do_cooldown
                ? (barge_in_requested_.load(std::memory_order_acquire) ? std::min<uint32_t>(150u, cfg_.post_playback_cooldown_ms) : cfg_.post_playback_cooldown_ms)
                : 0u;
            if (cooldown_ms > 0 && running_.load(std::memory_order_acquire)) {
                runtime_state_.store(4, std::memory_order_release);
                const auto c_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(cooldown_ms);
                while (running_.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < c_end) {
                    if (barge_in_requested_.load(std::memory_order_acquire) && !do_cooldown) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(15));
                }
            }
            std::array<int16_t, 512> discard{};
            while (rx_ring_.available_read() > 0) {
                if (rx_ring_.pop(discard.data(), discard.size()) == 0) break;
            }
            vad_reset_requested_.store(true, std::memory_order_release);
            barge_in_requested_.store(false, std::memory_order_release);
            runtime_state_.store(running_.load(std::memory_order_acquire) ? 1 : 0, std::memory_order_release);
        };

        // Drain any remaining rolling STT chunks belonging to this turn before finalizing.
        drain_rolling(slot_turn_gen);

        // 1. Burst / streaming-tail STT + ITN (`vad_eou -> stt_done`).
        runtime_state_.store(2, std::memory_order_release);
        SttResult stt_res{};
        if (cfg_.disable_speculative_rolling_stt == 0 &&
            stt_->supports_streaming() && worker_stream_started && worker_turn_gen == slot_turn_gen) {
            if (pcm.size() > streamed_samples) {
                std::vector<int16_t> tail(pcm.begin() + static_cast<ptrdiff_t>(streamed_samples), pcm.end());
                tail.resize(tail.size() + static_cast<size_t>(kSampleRateHz / 10), 0);  // 100 ms flush pad
                std::string c_unused, p_unused;
                stt_->feed_stream_chunk(tail.data(), tail.size(), kSampleRateHz, c_unused, p_unused);
            }
            stt_res = stt_->finish_stream();
            worker_stream_started = false;
        } else {
            if (stt_->supports_streaming()) stt_->reset_stream();
            worker_stream_started = false;
            stt_res = stt_->transcribe(pcm.data(), pcm.size(), kSampleRateHz);
        }
        tel.t_stt_done_ns = monotonic_now_ns();
        const std::string caller_text = stt_res.itn_text.empty() ? stt_res.raw_text : stt_res.itn_text;
        if (is_turn_cancelled() || !stt_res.ok || caller_text.empty()) {
            worker_spec_text.clear();
            finish_to_listening(false);
            telemetry_.record(tel);
            if (tel_fp) {
                MonotonicTelemetryRing::write_jsonl_line(tel_fp, tel);
                std::fflush(tel_fp);
            }
            continue;
        }
        if (!worker_spec_text.empty() && caller_text != worker_spec_text) {
            llm_->rollback_speculative_prefill();
        }
        worker_spec_text.clear();
        caller_history_.push_back(caller_text);
        {
            std::lock_guard<std::mutex> lk(ui_state_mu_);
            last_user_text_ = caller_text;
        }

        std::string tone = "warm";
        std::string action = "CONTINUE";
        std::string spoken;
        std::vector<std::string> clauses;

        int64_t t_llm_first_clause_ns = 0;
        int64_t t_llm_done_ns = 0;
        // 2. Guardrail 1 (<5 us DNC Interlock) runs BEFORE LLM (telecaller mode only).
        const bool is_telecaller = llm_->is_telecaller_model();
        const auto dnc_res = is_telecaller ? guardrails_.dnc.detect(caller_text)
                                           : decltype(guardrails_.dnc.detect(caller_text)){};
        if (dnc_res.triggered) {
            tel.dnc_interlock_fired = 1;
            tel.t_llm_first_tok_ns = monotonic_now_ns();
            t_llm_first_clause_ns = tel.t_llm_first_tok_ns;
            t_llm_done_ns = tel.t_llm_first_tok_ns;
            tone = "apologetic";
            action = "DNC";
            spoken = "माफ़ कीजिए, हम आपका नंबर अभी अपनी DNC सूची में डाल रहे हैं और दोबारा कॉल नहीं करेंगे। धन्यवाद।";
            clauses = {spoken};
        } else {
            // 3. Serialized Burst LLM (guaranteed non-overlapping with TTS and interruptible via turn_id).
            if (tts_active_.load(std::memory_order_acquire)) {
                overlap_violations_.fetch_add(1, std::memory_order_relaxed);
                tel.llm_tts_overlap_count += 1;
            }
            llm_active_.store(true, std::memory_order_release);
            LlmResponse llm_res{};
            if (is_telecaller) {
                llm_res = llm_->generate(build_turn_prompt(caller_text), &barge_in_requested_);
            } else {
                std::string sys_p;
                std::vector<ChatTurn> hist_vec;
                {
                    std::lock_guard<std::mutex> lk(ui_state_mu_);
                    sys_p = custom_system_prompt_;
                    hist_vec.assign(chat_history_.begin(), chat_history_.end());
                }
                llm_res = llm_->generate_chat(sys_p, hist_vec, caller_text, &barge_in_requested_);
            }
            llm_active_.store(false, std::memory_order_release);

            tel.t_llm_first_tok_ns = llm_res.t_first_token_ns > 0 ? llm_res.t_first_token_ns : monotonic_now_ns();
            t_llm_first_clause_ns = llm_res.t_first_clause_ns > 0 ? llm_res.t_first_clause_ns : monotonic_now_ns();
            t_llm_done_ns = llm_res.t_done_ns > 0 ? llm_res.t_done_ns : monotonic_now_ns();
            if (!llm_res.ok || is_turn_cancelled()) {
                llm_->reset_transient_kv();
                finish_to_listening(false);
                telemetry_.record(tel);
                if (tel_fp) {
                    MonotonicTelemetryRing::write_jsonl_line(tel_fp, tel);
                    std::fflush(tel_fp);
                }
                continue;
            }
            tone = llm_res.tone;
            action = llm_res.action;
            spoken = llm_res.spoken_reply;
            clauses = llm_res.clauses;

            // 4. Guardrail 4 (<50 us Pre-TTS [FACTS] & TRAI verifier) applies only when [FACTS] telecaller prompt is active.
            std::string cur_prompt;
            {
                std::lock_guard<std::mutex> lk(ui_state_mu_);
                cur_prompt = custom_system_prompt_;
            }
            const bool apply_facts_guardrail =
                is_telecaller && (cur_prompt.empty() || cur_prompt.rfind("[FACTS:", 0) == 0);
            if (apply_facts_guardrail) {
                const auto g4 = guardrails_.pre_tts.verify(spoken, caller_history_, action);
                if (!g4.passed) {
                    tel.guardrail4_blocked = 1;
                    tone = "apologetic";
                    action = "CALLBACK_PM";
                    spoken = "माफ़ कीजिए सर, इस सटीक जानकारी की पुष्टि करके हमारी टीम आपको 10:00 से 19:00 IST के बीच कॉल करेगी।";
                    clauses = {spoken};
                }
            }
        }

        if (is_turn_cancelled()) {
            llm_->reset_transient_kv();
            finish_to_listening(false);
            continue;
        }

        // Record clean turn in rolling 3-turn conversation history.
        {
            std::lock_guard<std::mutex> lk(ui_state_mu_);
            last_ai_text_ = spoken;
            chat_history_.push_back(ChatTurn{caller_text, spoken});
            while (chat_history_.size() > 3) {
                chat_history_.pop_front();
            }
        }

        // 5. Burst TTS + immediate chunk streaming into TX SPSC ring (half-duplex locked on speakerphone).
        runtime_state_.store(3, std::memory_order_release);
        ai_speaking_.store(true, std::memory_order_release);
        std::vector<int16_t> stitched_tail;
        bool has_prime = false;

        int64_t t_first_matcha_done_ns = 0;
        int64_t t_vocoder_all_done_ns = 0;
        size_t total_tts_samples = 0;
        for (size_t ci = 0; ci < clauses.size(); ++ci) {
            if (is_turn_cancelled()) {
                break;
            }
            if (llm_active_.load(std::memory_order_acquire)) {
                overlap_violations_.fetch_add(1, std::memory_order_relaxed);
                tel.llm_tts_overlap_count += 1;
            }
            bool crossfaded_clause_start = false;
            tts_active_.store(true, std::memory_order_release);
            TtsAudioChunk chunk = tts_->synthesize_clause_stream(
                clauses[ci], tone, [&](const int16_t* c_pcm, size_t c_n) -> bool {
                    if (is_turn_cancelled()) {
                        return false;
                    }
                    if (!c_pcm || c_n == 0) return true;
                    total_tts_samples += c_n;
                    if (tel.t_tts_first_chunk_ns == 0) {
                        tel.t_tts_first_chunk_ns = monotonic_now_ns();
                    }

                    if (!has_prime) {
                        ClauseStitcher::append_comfort_prime(stitched_tail);
                        has_prime = true;
                        stitched_tail.insert(stitched_tail.end(), c_pcm, c_pcm + c_n);
                        crossfaded_clause_start = true;
                    } else if (!crossfaded_clause_start) {
                        std::vector<int16_t> piece(c_pcm, c_pcm + c_n);
                        if (stitched_tail.size() >= kCrossfadeSamples && piece.size() >= kCrossfadeSamples) {
                            ClauseStitcher::append_clause_crossfade(stitched_tail, piece);
                        } else {
                            stitched_tail.insert(stitched_tail.end(), piece.begin(), piece.end());
                        }
                        crossfaded_clause_start = true;
                    } else {
                        stitched_tail.insert(stitched_tail.end(), c_pcm, c_pcm + c_n);
                    }

                    const size_t keep_tail = (ci + 1 < clauses.size() && stitched_tail.size() > kCrossfadeSamples)
                                                 ? kCrossfadeSamples
                                                 : (ci + 1 < clauses.size() ? stitched_tail.size() : 0);
                    const size_t emit_n = stitched_tail.size() - keep_tail;
                    if (emit_n > 0 && !is_turn_cancelled()) {
                        tx_ring_.push(stitched_tail.data(), emit_n);
                        stitched_tail.erase(stitched_tail.begin(),
                                            stitched_tail.begin() + static_cast<ptrdiff_t>(emit_n));
                        if (tel.t_tx_audio_played_ns == 0) {
                            tel.t_tx_audio_played_ns = monotonic_now_ns();
                        }
                    }
                    return true;
                });
            tts_active_.store(false, std::memory_order_release);

            if (!chunk.ok) continue;
            if (t_first_matcha_done_ns == 0 && chunk.t_matcha_done_ns > 0) t_first_matcha_done_ns = chunk.t_matcha_done_ns;
            if (chunk.t_vocoder_all_done_ns > 0) t_vocoder_all_done_ns = chunk.t_vocoder_all_done_ns;
            if (tel.t_tts_first_chunk_ns == 0) {
                tel.t_tts_first_chunk_ns =
                    chunk.t_first_chunk_ns > 0 ? chunk.t_first_chunk_ns : monotonic_now_ns();
            }
            if (ci + 1 < clauses.size() && !is_turn_cancelled()) {
                ClauseStitcher::append_breath_gap(stitched_tail);
            }
        }

        if (!stitched_tail.empty() && !is_turn_cancelled()) {
            tx_ring_.push(stitched_tail.data(), stitched_tail.size());
            if (tel.t_tx_audio_played_ns == 0) tel.t_tx_audio_played_ns = monotonic_now_ns();
        }
        if (!is_turn_cancelled() && is_terminal_action(action)) {
            std::vector<int16_t> drain_buf;
            ClauseStitcher::append_pre_hangup_drain(drain_buf);
            tx_ring_.push(drain_buf.data(), drain_buf.size());
        }

        const double tts_gen_ms = (t_vocoder_all_done_ns > tel.t_tts_first_chunk_ns && tel.t_tts_first_chunk_ns > 0)
            ? static_cast<double>(t_vocoder_all_done_ns - tel.t_tts_first_chunk_ns) / 1e6
            : 0.0;
        (void)tts_gen_ms;
        UBVY_TURN_LOG("[turn=%llu] STT=\"%s\" | LLM=\"%s\" | tts_ms=%.1f | state=%s",
                      static_cast<unsigned long long>(slot_turn_id),
                      caller_text.c_str(),
                      spoken.c_str(),
                      tts_gen_ms,
                      is_turn_cancelled() ? "interrupted" : "speaking");

        // Wait until TX ring drains and hardware AudioTrack finishes speaking when half-duplex cooldown is enabled.
        if (cfg_.post_playback_cooldown_ms > 0) {
            while (!is_turn_cancelled() && tx_ring_.available_read() > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            const auto hw_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
            while (!is_turn_cancelled() && speaker_hw_active_.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < hw_deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        tel.t_bargein_detect_ns = last_bargein_detect_ns_.load(std::memory_order_acquire);
        tel.t_tx_flush_done_ns = last_tx_flush_done_ns_.load(std::memory_order_acquire);
        tel.t_llm_first_clause_ns = t_llm_first_clause_ns;
        tel.t_tts_done_ns = t_vocoder_all_done_ns;
        {
            std::lock_guard<std::mutex> lk(ui_state_mu_);
            latest_ui_tel_ = tel;
            has_ui_tel_ = true;
        }
        finish_to_listening(cfg_.post_playback_cooldown_ms > 0);

        const char* s0_timing = std::getenv("UBVY_STAGE0_TIMING");
        if (s0_timing && s0_timing[0] == '1' && tel.t_vad_eou_ns > 0) {
            auto rel = [&](int64_t t) -> double {
                return (t > tel.t_vad_eou_ns) ? static_cast<double>(t - tel.t_vad_eou_ns) / 1e6 : 0.0;
            };
            std::fprintf(
                stderr,
                "[STAGE0_TURN_TIMING] {\"vad_eou_ms\":0.0,\"stt_done_ms\":%.2f,\"llm_first_tok_ms\":%.2f,"
                "\"llm_first_clause_ready_ms\":%.2f,\"llm_done_ms\":%.2f,\"matcha_first_clause_done_ms\":%.2f,"
                "\"vocoder_first_chunk_done_ms\":%.2f,\"vocoder_all_done_ms\":%.2f,\"tx_played_ms\":%.2f,"
                "\"clauses_count\":%zu,\"total_tts_samples\":%zu,\"spoken_bytes\":%zu}\n",
                rel(tel.t_stt_done_ns),
                rel(tel.t_llm_first_tok_ns),
                rel(t_llm_first_clause_ns),
                rel(t_llm_done_ns),
                rel(t_first_matcha_done_ns),
                rel(tel.t_tts_first_chunk_ns),
                rel(t_vocoder_all_done_ns),
                rel(tel.t_tx_audio_played_ns),
                clauses.size(),
                total_tts_samples,
                spoken.size());
        }

        telemetry_.record(tel);
        if (tel_fp) {
            MonotonicTelemetryRing::write_jsonl_line(tel_fp, tel);
            std::fflush(tel_fp);
        }
    }

    if (tel_fp) std::fclose(tel_fp);
}

}  // namespace ubvy

// ---------------- C ABI Implementation ----------------

extern "C" {

const char* ubvy_version(void) {
    return "ubvy-voice-runtime/1.0.0-zero-python";
}

ubvy_engine_t* ubvy_engine_create(const ubvy_runtime_config_t* cfg) {
    if (!cfg) return nullptr;
    auto* eng = new ubvy::UbvyRuntimeEngine(*cfg);
    if (!eng->initialize()) {
        delete eng;
        return nullptr;
    }
    return reinterpret_cast<ubvy_engine_t*>(eng);
}

void ubvy_engine_destroy(ubvy_engine_t* eng) {
    delete reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng);
}

int ubvy_load_facts_json(ubvy_engine_t* eng, const char* facts_json_path) {
    if (!eng || !facts_json_path) return -1;
    return reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->load_facts_json(facts_json_path) ? 0 : -1;
}

int ubvy_start(ubvy_engine_t* eng) {
    if (!eng) return -1;
    return reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->start() ? 0 : -1;
}

void ubvy_stop(ubvy_engine_t* eng) {
    if (eng) reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->stop();
}

size_t ubvy_push_rx_pcm(ubvy_engine_t* eng, const int16_t* samples, size_t n) {
    if (!eng) return 0;
    return reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->push_rx_pcm(samples, n);
}

size_t ubvy_pop_tx_pcm(ubvy_engine_t* eng, int16_t* out, size_t max_samples) {
    if (!eng) return 0;
    return reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->pop_tx_pcm(out, max_samples);
}

void ubvy_request_barge_in(ubvy_engine_t* eng) {
    if (eng) reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->request_barge_in();
}

int ubvy_poll_telemetry(ubvy_engine_t* eng, ubvy_turn_telemetry_t* out) {
    if (!eng || !out) return 0;
    return reinterpret_cast<ubvy::UbvyRuntimeEngine*>(eng)->poll_telemetry(*out) ? 1 : 0;
}

}  // extern "C"
