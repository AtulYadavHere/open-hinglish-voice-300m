#ifndef UBVY_C_API_H
#define UBVY_C_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
  #ifdef UBVY_BUILDING_DLL
    #define UBVY_API __declspec(dllexport)
  #else
    #define UBVY_API
  #endif
#else
  #define UBVY_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ubvy_engine_t ubvy_engine_t;

typedef struct ubvy_turn_telemetry_t {
  int64_t t_speech_start_ns;
  int64_t t_vad_eou_ns;
  int64_t t_stt_done_ns;
  int64_t t_llm_first_tok_ns;
  int64_t t_tts_first_chunk_ns;
  int64_t t_tx_audio_played_ns;
  int64_t t_bargein_detect_ns;
  int64_t t_tx_flush_done_ns;
  uint32_t llm_tts_overlap_count;
  uint8_t dnc_interlock_fired;
  uint8_t guardrail4_blocked;
  float wada_snr_db;
  float yin_f0_hz;
  int64_t t_llm_first_clause_ns;
  int64_t t_tts_done_ns;
} ubvy_turn_telemetry_t;

typedef struct ubvy_runtime_config_t {
  const char* guardrails_json_path;
  const char* facts_json_path;
  const char* gbnf_path;
  const char* telemetry_jsonl_path;
  uint32_t sample_rate_hz;      /* 16000 */
  uint32_t max_threads_ai;      /* 1..2 on 2-core CPUs */
  uint8_t enable_ngram_simple;  /* opt-in llama.cpp ngram-simple n=2..4 m=6..10 */
  uint8_t use_mock_engines;     /* 1 for synthetic loopback tests */
  const char* llm_gguf_path;    /* optional override path to mixed GGUF */
  const char* stt_cact_path;    /* optional override path to shruti.cact */
  const char* matcha_onnx_path; /* optional override path to Matcha-12M ONNX */
  const char* vocos_onnx_path;  /* optional override path to Vocos-6M ONNX */
  const char* matcha_vocab_path; /* optional override path to matcha_vocab.json */
  const char* hinglish_lexicon_path; /* optional override path to hinglish_lexicon.json */
  const char* phonon_model_dir;  /* directory containing gradium/phonon-40m-hi (model.q8.gguf) */
  const char* phonon_voice;      /* default-voice, female_neha, female_priya, male_siddharth, male_aditya */
  const char* ptts_ffi_lib_path; /* optional path to compiled libptts_ffi.so */
  const char* ptts_cli_bin_path; /* fallback standalone ptts CLI binary if libptts_ffi absent */
  uint8_t use_legacy_matcha_tts; /* 0 = Phonon-40M-hi default, 1 = legacy --legacy-matcha-tts */
  const char* phonon_quant;      /* "q4k" or "q8" / "q8_0" */
  /* Phase 2-3 mobile coordination & VAD controls (0 = desktop test defaults) */
  float vad_threshold;                /* 0 -> 0.45f default; Android sets 0.65f */
  float vad_min_rms;                  /* 0 -> disabled; Android sets 0.02f */
  uint32_t min_speech_ms;             /* 0 -> disabled; Android sets 320 ms */
  uint32_t eou_silence_ms;            /* 0 -> 210 ms default; Android sets 550 ms */
  uint32_t post_playback_cooldown_ms; /* 0 -> disabled; Android sets 450 ms */
  uint8_t half_duplex_speakerphone;   /* 1 -> gate mic during THINKING/SPEAKING/COOLDOWN */
  uint8_t allow_voice_barge_in;       /* 0 -> Tap-to-Interrupt only; 1 -> voice barge-in allowed */
  uint8_t disable_speculative_rolling_stt; /* 1 -> wait cleanly for EOU per turn_id */
} ubvy_runtime_config_t;

UBVY_API const char* ubvy_version(void);
UBVY_API ubvy_engine_t* ubvy_engine_create(const ubvy_runtime_config_t* cfg);
UBVY_API void ubvy_engine_destroy(ubvy_engine_t* engine);

UBVY_API int ubvy_load_facts_json(ubvy_engine_t* engine, const char* facts_json_path);
UBVY_API int ubvy_start(ubvy_engine_t* engine);
UBVY_API void ubvy_stop(ubvy_engine_t* engine);

/* Zero-allocation real-time audio ring push/pop (`16 kHz s16le` mono) */
UBVY_API size_t ubvy_push_rx_pcm(ubvy_engine_t* engine, const int16_t* samples, size_t n_samples);
UBVY_API size_t ubvy_pop_tx_pcm(ubvy_engine_t* engine, int16_t* out_samples, size_t max_samples);
UBVY_API void ubvy_request_barge_in(ubvy_engine_t* engine);

/* Poll most recent turn telemetry snapshot (returns 1 if updated, 0 otherwise) */
UBVY_API int ubvy_poll_telemetry(ubvy_engine_t* engine, ubvy_turn_telemetry_t* out_telemetry);

#ifdef __cplusplus
}
#endif

#endif /* UBVY_C_API_H */
