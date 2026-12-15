#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ubvy/guardrails.hpp"
#include "ubvy/matcha_frontend.hpp"

#ifdef UBVY_USE_SHRUTI_ONNX
#error "Shruti-ONNX is forbidden in ubvy-voice/runtime; use Cactus needle (shruti.cact)."
#endif

namespace ubvy {

// Strip stray <...>/[...] tags and collapse >=3 consecutive 1..3-word repetition loops (<0.1 ms).
std::string sanitize_stt_transcript(const std::string& raw_utf8);

// ---------------- STT Interface ----------------

struct SttConfig {
    std::string model_path = "models/shruti.cact";
    int sample_rate_hz = 16000;
    int pre_roll_ms = 200;
    int trailing_pad_ms = 250;
    std::vector<std::string> keywords;
};

struct SttResult {
    bool ok = false;
    std::string raw_text;
    std::string itn_text;
    std::string caller_emotion = "neutral";
    float speaking_rate = 1.0f;
    std::string error;
};

class ISttEngine {
public:
    virtual ~ISttEngine() = default;
    virtual bool load(const SttConfig& cfg) = 0;
    virtual void set_keywords(const std::vector<std::string>& keywords) = 0;
    virtual SttResult transcribe(const int16_t* pcm, size_t num_samples, int sample_rate_hz) = 0;
    virtual bool supports_streaming() const noexcept { return false; }
    virtual bool feed_stream_chunk(const int16_t* pcm,
                                   size_t num_samples,
                                   int sample_rate_hz,
                                   std::string& out_committed,
                                   std::string& out_pending) {
        (void)pcm;
        (void)num_samples;
        (void)sample_rate_hz;
        out_committed.clear();
        out_pending.clear();
        return false;
    }
    virtual SttResult finish_stream() { return SttResult{}; }
    virtual void reset_stream() {}
    virtual bool is_loaded() const noexcept = 0;
    virtual const char* backend_name() const noexcept = 0;
};

// Cactus Needle C API adapter (`cactus_load`, `cactus_transcribe`, `cactus_stream_transcribe_process`).
class CactusNeedleSttAdapter final : public ISttEngine {
public:
    ~CactusNeedleSttAdapter() override;
    bool load(const SttConfig& cfg) override;
    void set_keywords(const std::vector<std::string>& keywords) override;
    SttResult transcribe(const int16_t* pcm, size_t num_samples, int sample_rate_hz) override;
    bool supports_streaming() const noexcept override;
    bool feed_stream_chunk(const int16_t* pcm,
                           size_t num_samples,
                           int sample_rate_hz,
                           std::string& out_committed,
                           std::string& out_pending) override;
    SttResult finish_stream() override;
    void reset_stream() override;
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "cactus_needle_w4a8"; }

    static std::vector<int16_t> apply_preroll_and_trailing_pad(const int16_t* pcm,
                                                              size_t num_samples,
                                                              int sample_rate_hz,
                                                              int pre_roll_ms = 200,
                                                              int trailing_pad_ms = 250);

private:
    mutable std::mutex stt_mu_;
    SttConfig cfg_;
    bool loaded_ = false;
    void* handle_ = nullptr;
    std::string stream_committed_;
    std::string stream_pending_;
    bool stream_active_ = false;
};

class MockSttEngine final : public ISttEngine {
public:
    bool load(const SttConfig& cfg) override;
    void set_keywords(const std::vector<std::string>& keywords) override { cfg_.keywords = keywords; }
    SttResult transcribe(const int16_t* pcm, size_t num_samples, int sample_rate_hz) override;
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "mock_stt"; }

    void set_scripted_transcripts(std::vector<std::string> transcripts);

private:
    mutable std::mutex stt_mu_;
    SttConfig cfg_;
    bool loaded_ = false;
    std::vector<std::string> scripted_;
    size_t cursor_ = 0;
};

// ---------------- LLM Interface ----------------

struct LlmConfig {
    std::string gguf_path = "models/ubvy_voice_116m_mixed.gguf";
    int n_ctx = 512;
    int n_threads = 2;
    bool kv_cache_q8_0 = true;
    bool enable_ngram_simple = false;
    int ngram_n_min = 2;
    int ngram_n_max = 4;
    int ngram_m_min = 6;
    int ngram_m_max = 10;
    float max_p_drop = 0.40f;
};

struct LlmResponse {
    bool ok = false;
    std::string full_text;
    std::string tone = "warm";
    std::string action = "CONTINUE";
    std::string spoken_reply;
    std::vector<std::string> clauses;
    float p_drop = 0.0f;
    bool p_drop_fallback_triggered = false;
    int64_t t_first_token_ns = 0;
    int64_t t_first_clause_ns = 0;
    int64_t t_done_ns = 0;
    double ttft_ms = 0.0;
    double decode_tok_per_s = 0.0;
    double kv_restore_us = 0.0;
    int32_t generated_tokens = 0;
    int32_t ngram_accepted_tokens = 0;
    std::string error;
};

struct ChatTurn {
    std::string user;
    std::string assistant;
};

class ILlmEngine {
public:
    virtual ~ILlmEngine() = default;
    virtual bool load(const LlmConfig& cfg, const GuardrailsBundle& guardrails) = 0;
    virtual bool snapshot_facts_prefix(const std::string& facts_prompt_header) = 0;
    virtual bool begin_speculative_prefill(const std::string& partial_caller_text) = 0;
    virtual bool rollback_speculative_prefill() = 0;
    virtual void reset_transient_kv() {}
    virtual LlmResponse generate(const std::string& turn_prompt,
                                 const std::atomic<bool>* cancel_flag = nullptr) = 0;
    virtual LlmResponse generate_chat(const std::string& system_prompt,
                                      const std::vector<ChatTurn>& history,
                                      const std::string& user_text,
                                      const std::atomic<bool>* cancel_flag = nullptr) {
        (void)history;
        std::string p = system_prompt.empty() ? user_text : (system_prompt + "\n" + user_text);
        return generate(p, cancel_flag);
    }
    virtual bool is_telecaller_model() const noexcept { return true; }
    virtual bool is_loaded() const noexcept = 0;
    virtual const char* backend_name() const noexcept = 0;
};

// llama.cpp native C API adapter (KV snapshot/rollback, Q8_0 KV, logit bias, GBNF + p_drop, opt-in ngram-simple).
class LlamaCppLlmAdapter final : public ILlmEngine {
public:
    ~LlamaCppLlmAdapter() override;
    bool load(const LlmConfig& cfg, const GuardrailsBundle& guardrails) override;
    bool snapshot_facts_prefix(const std::string& facts_prompt_header) override;
    bool begin_speculative_prefill(const std::string& partial_caller_text) override;
    bool rollback_speculative_prefill() override;
    void reset_transient_kv() override;
    LlmResponse generate(const std::string& turn_prompt,
                         const std::atomic<bool>* cancel_flag = nullptr) override;
    LlmResponse generate_chat(const std::string& system_prompt,
                              const std::vector<ChatTurn>& history,
                              const std::string& user_text,
                              const std::atomic<bool>* cancel_flag = nullptr) override;
    bool is_telecaller_model() const noexcept override { return is_telecaller_model_; }
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "llama_cpp_mixed_gguf"; }

    const std::vector<uint8_t>& frozen_kv_snapshot() const noexcept { return kv_prefix_snapshot_; }

private:
    mutable std::mutex llm_mu_;
    LlmConfig cfg_;
    bool loaded_ = false;
    bool is_telecaller_model_ = true;
    const GuardrailsBundle* guardrails_ = nullptr;
    std::vector<LogitBiasEntry> logit_biases_;
    std::string gbnf_grammar_;
    std::vector<uint8_t> kv_prefix_snapshot_;
    std::string prefix_text_;
    int32_t prefix_token_count_ = 0;
    int32_t speculative_pos_start_ = 0;
    std::string spec_prefill_text_;
    std::vector<int32_t> spec_prefill_toks_;
    int32_t n_vocab_ = 0;
    void* model_ = nullptr;
    void* ctx_ = nullptr;
    const void* vocab_ = nullptr;
};

class MockLlmEngine final : public ILlmEngine {
public:
    bool load(const LlmConfig& cfg, const GuardrailsBundle& guardrails) override;
    bool snapshot_facts_prefix(const std::string& facts_prompt_header) override;
    bool begin_speculative_prefill(const std::string& partial_caller_text) override;
    bool rollback_speculative_prefill() override;
    LlmResponse generate(const std::string& turn_prompt,
                         const std::atomic<bool>* cancel_flag = nullptr) override;
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "mock_llm"; }

    void set_scripted_responses(std::vector<std::string> raw_completions);
    int speculative_rollbacks() const noexcept { return speculative_rollbacks_; }
    bool has_kv_snapshot() const noexcept { return !cached_facts_header_.empty(); }

private:
    LlmConfig cfg_;
    bool loaded_ = false;
    std::vector<LogitBiasEntry> biases_;
    std::string gbnf_;
    std::string cached_facts_header_;
    int speculative_rollbacks_ = 0;
    std::vector<std::string> scripted_;
    size_t cursor_ = 0;
};

// ---------------- TTS Interface ----------------

struct TtsConfig {
    std::string matcha_onnx_path = "models/matcha_12m_int8.onnx";
    std::string vocos_onnx_path = "models/vocos_6m_int8.onnx";
    std::string vocab_json_path = "../scripts/matcha_vocab.json";
    std::string lexicon_json_path = "../scripts/hinglish_lexicon.json";
    int32_t speaker_id = 0;  // 0=Rasa_Hindi_Female, 1=Rasa_Hindi_Male
    int euler_steps = 4;     // Hard floor >= 4 Euler steps
    int sample_rate_hz = 16000;
    bool slaney_mel = true;
    int overlap_discard_frames = 6;  // 4..8 frames overlap-discard
    bool disable_cpu_mem_arena = true;
    bool disable_mem_pattern = true;
    bool ort_sequential = true;
    int intra_op_num_threads = 2;
    int inter_op_num_threads = 1;
    std::string phonon_model_dir = "../artifacts/phonon-40m-hi";
    std::string phonon_voice = "";
    std::string ptts_ffi_lib_path = "";
    std::string ptts_cli_bin_path = "";
    std::string phonon_quant = "q8_0";
    int rayon_num_threads = 2;
    float phonon_temperature = 0.3f;
    uint64_t phonon_seed = 0;
};

struct TtsAudioChunk {
    bool ok = false;
    std::vector<int16_t> pcm;
    int64_t t_first_chunk_ns = 0;
    int64_t t_matcha_done_ns = 0;
    int64_t t_vocoder_all_done_ns = 0;
    std::string error;
};

class ITtsEngine {
public:
    using PcmChunkCallback = std::function<bool(const int16_t* pcm, size_t n_samples)>;

    virtual ~ITtsEngine() = default;
    virtual bool load(const TtsConfig& cfg) = 0;
    virtual TtsAudioChunk synthesize_clause(const std::string& text_utf8, const std::string& tone_name) = 0;
    virtual TtsAudioChunk synthesize_clause_stream(const std::string& text_utf8,
                                                   const std::string& tone_name,
                                                   const PcmChunkCallback& on_pcm) {
        TtsAudioChunk chunk = synthesize_clause(text_utf8, tone_name);
        if (chunk.ok && !chunk.pcm.empty() && on_pcm) {
            on_pcm(chunk.pcm.data(), chunk.pcm.size());
        }
        return chunk;
    }
    virtual bool is_loaded() const noexcept = 0;
    virtual const char* backend_name() const noexcept = 0;
};

int32_t tone_name_to_id(const std::string& tone_name) noexcept;

// Native gradium/phonon-40m-hi adapter via libptts_ffi (`ptts_new`/`ptts_speak`) with
// stateful streaming 24 kHz -> 16 kHz resampling and standalone `ptts` pipe bridge fallback.
class PhononTtsAdapter final : public ITtsEngine {
public:
    ~PhononTtsAdapter() override;
    bool load(const TtsConfig& cfg) override;
    bool set_voice(const std::string& voice_name);
    TtsAudioChunk synthesize_clause(const std::string& text_utf8, const std::string& tone_name) override;
    TtsAudioChunk synthesize_clause_stream(const std::string& text_utf8,
                                           const std::string& tone_name,
                                           const PcmChunkCallback& on_pcm) override;
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return backend_label_.c_str(); }
    const std::string& loaded_weights_name() const noexcept { return weights_name_; }
    bool using_ffi() const noexcept { return using_ffi_; }

    // Exposed static helper for unit-testing stateful 24 kHz -> 16 kHz streaming resampling.
    static void resample_24k_to_16k_chunk(const float* pcm_24k,
                                          size_t n_24k,
                                          double& phase_pos,
                                          float& prev_sample,
                                          bool& has_prev,
                                          std::vector<int16_t>& out_16k);

private:
    TtsConfig cfg_;
    bool loaded_ = false;
    bool using_ffi_ = false;
    std::string backend_label_ = "phonon_40m_hi_ptts";
    std::string weights_name_ = "model.q8.gguf";
    MatchaTextFrontend frontend_;
    void* ffi_dl_ = nullptr;
    void* ffi_api_ = nullptr;
    void* ptts_handle_ = nullptr;
    std::string cli_bin_path_;
};

// ONNX Runtime Matcha-12M (4-step Euler floor, 6 tones) + Vocos-6M (16 kHz Slaney mel, overlap-discard).
class MatchaVocosOrtAdapter final : public ITtsEngine {
public:
    ~MatchaVocosOrtAdapter() override;
    bool load(const TtsConfig& cfg) override;
    bool set_voice(const std::string& voice_name);
    TtsAudioChunk synthesize_clause(const std::string& text_utf8, const std::string& tone_name) override;
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "matcha12m_vocos6m_ort"; }

    bool mem_arena_disabled() const noexcept { return cfg_.disable_cpu_mem_arena; }
    bool mem_pattern_disabled() const noexcept { return cfg_.disable_mem_pattern; }
    bool ort_sequential_enabled() const noexcept { return cfg_.ort_sequential; }
    bool ort_active() const noexcept { return matcha_session_ != nullptr && vocos_session_ != nullptr; }
    const MatchaTextFrontend& frontend() const noexcept { return frontend_; }

private:
    TtsConfig cfg_;
    bool loaded_ = false;
    MatchaTextFrontend frontend_;
    void* ort_dl_ = nullptr;
    const void* ort_api_ = nullptr;
    void* ort_env_ = nullptr;
    void* ort_mem_info_ = nullptr;
    void* matcha_session_ = nullptr;
    void* vocos_session_ = nullptr;
};

class MockTtsEngine final : public ITtsEngine {
public:
    bool load(const TtsConfig& cfg) override;
    bool set_voice(const std::string& voice_name);
    TtsAudioChunk synthesize_clause(const std::string& text_utf8, const std::string& tone_name) override;
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "mock_tts"; }

private:
    TtsConfig cfg_;
    bool loaded_ = false;
};

// Parse `[TONE: x][ACTION: y] reply...` and split into natural speech clauses.
void parse_llm_completion(const std::string& completion,
                          std::string& out_tone,
                          std::string& out_action,
                          std::string& out_spoken,
                          std::vector<std::string>& out_clauses);

}  // namespace ubvy
