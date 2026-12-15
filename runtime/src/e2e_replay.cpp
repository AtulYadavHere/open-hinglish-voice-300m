#include "ubvy/daemon.hpp"
#include "ubvy/engines.hpp"
#include "ubvy/guardrails.hpp"
#include "ubvy/hindi_itn.hpp"
#include "ubvy/telemetry.hpp"
#include "ubvy/ubvy_c_api.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct MemSnap {
    double vm_rss_mb = 0.0;
    double pss_mb = 0.0;
};

MemSnap read_proc_mem() {
    MemSnap m{};
#if defined(__linux__)
    std::ifstream in("/proc/self/smaps_rollup");
    std::string line;
    while (std::getline(in, line)) {
        long kb = 0;
        if (line.rfind("Rss:", 0) == 0 && std::sscanf(line.c_str() + 4, "%ld", &kb) == 1) {
            m.vm_rss_mb = static_cast<double>(kb) / 1024.0;
        } else if (line.rfind("Pss:", 0) == 0 && std::sscanf(line.c_str() + 4, "%ld", &kb) == 1) {
            m.pss_mb = static_cast<double>(kb) / 1024.0;
        }
    }
#endif
    return m;
}

std::vector<int16_t> read_wav_pcm16(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.good()) return {};
    f.seekg(0, std::ios::end);
    const std::streamoff sz = f.tellg();
    if (sz <= 44) return {};
    f.seekg(44, std::ios::beg);
    std::vector<int16_t> pcm(static_cast<size_t>((sz - 44) / 2));
    f.read(reinterpret_cast<char*>(pcm.data()), static_cast<std::streamsize>(pcm.size() * sizeof(int16_t)));
    return pcm;
}

void write_wav_pcm16(const std::string& path, const std::vector<int16_t>& pcm, uint32_t sr = 16000) {
    std::ofstream out(path, std::ios::binary);
    if (!out.good()) return;
    const uint32_t data_bytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    const uint32_t riff_sz = 36u + data_bytes;
    const uint16_t audio_fmt = 1u;
    const uint16_t ch = 1u;
    const uint32_t byte_rate = sr * ch * 2u;
    const uint16_t block_align = ch * 2u;
    const uint16_t bps = 16u;
    out.write("RIFF", 4);
    out.write(reinterpret_cast<const char*>(&riff_sz), 4);
    out.write("WAVEfmt ", 8);
    const uint32_t fmt_sz = 16u;
    out.write(reinterpret_cast<const char*>(&fmt_sz), 4);
    out.write(reinterpret_cast<const char*>(&audio_fmt), 2);
    out.write(reinterpret_cast<const char*>(&ch), 2);
    out.write(reinterpret_cast<const char*>(&sr), 4);
    out.write(reinterpret_cast<const char*>(&byte_rate), 4);
    out.write(reinterpret_cast<const char*>(&block_align), 2);
    out.write(reinterpret_cast<const char*>(&bps), 2);
    out.write("data", 4);
    out.write(reinterpret_cast<const char*>(&data_bytes), 4);
    if (data_bytes > 0) out.write(reinterpret_cast<const char*>(pcm.data()), data_bytes);
}

std::string json_esc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else o.push_back(static_cast<char>(c));
    }
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    std::string stt_cact = "../artifacts/stt-v1/shruti_telephony_v1.cact";
    std::string llm_gguf = "../artifacts/llm-v3/ubvy_voice_116m_mixed.gguf";
    std::string phonon_dir = "../artifacts/phonon-40m-hi";
    std::string phonon_voice = "";
    std::string phonon_quant = "q8_0";
    std::string matcha_onnx = "../artifacts/tts-hifigan-16k/matcha_12m_best_n6_qdq.onnx";
    std::string vocos_onnx = "../artifacts/tts-hifigan-16k/hifigan_16k_qdq.onnx";
    std::string out_json = "../artifacts/e2e_replay/e2e_replay_3model_phonon_report.json";
    std::string out_wav = "../artifacts/e2e_replay/e2e_phonon_40m_hi.wav";
    bool legacy_matcha = false;
    for (int i = 1; i + 1 < argc || i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--legacy-matcha-tts") {
            legacy_matcha = true;
            out_json = "../artifacts/e2e_replay/e2e_replay_4model_report.json";
            out_wav = "../artifacts/e2e_replay/e2e_tts_hifigan_out.wav";
        } else if (i + 1 < argc) {
            if (arg == "--stt") stt_cact = argv[++i];
            else if (arg == "--llm") llm_gguf = argv[++i];
            else if (arg == "--phonon-dir") phonon_dir = argv[++i];
            else if (arg == "--voice") phonon_voice = argv[++i];
            else if (arg == "--quant") phonon_quant = argv[++i];
            else if (arg == "--matcha") matcha_onnx = argv[++i];
            else if (arg == "--vocos") vocos_onnx = argv[++i];
            else if (arg == "--out") out_json = argv[++i];
            else if (arg == "--out-wav") out_wav = argv[++i];
        }
    }
    const std::string guardrails_json = "../config/runtime_guardrails.json";
    const std::string gbnf_path = "../config/telecaller.gbnf";
    const std::string facts_path = "../config/demo_shop_facts.json";
    const std::string tel_path = "build/e2e_telemetry.jsonl";
    const std::string vocab_path = "../config/matcha_vocab.json";
    const std::string lex_path = "../config/hinglish_lexicon.json";
    std::remove(tel_path.c_str());

    ubvy_runtime_config_t cfg{};
    cfg.sample_rate_hz = 16000;
    cfg.max_threads_ai = 2;
    cfg.guardrails_json_path = guardrails_json.c_str();
    cfg.facts_json_path = facts_path.c_str();
    cfg.gbnf_path = gbnf_path.c_str();
    cfg.telemetry_jsonl_path = tel_path.c_str();
    cfg.llm_gguf_path = llm_gguf.c_str();
    cfg.stt_cact_path = stt_cact.c_str();
    cfg.matcha_onnx_path = matcha_onnx.c_str();
    cfg.vocos_onnx_path = vocos_onnx.c_str();
    cfg.matcha_vocab_path = vocab_path.c_str();
    cfg.hinglish_lexicon_path = lex_path.c_str();
    cfg.phonon_model_dir = phonon_dir.c_str();
    cfg.phonon_voice = phonon_voice.empty() ? nullptr : phonon_voice.c_str();
    cfg.use_legacy_matcha_tts = legacy_matcha ? 1 : 0;
    cfg.use_mock_engines = 0;
    cfg.enable_ngram_simple = 0;

    auto stt = std::make_unique<ubvy::CactusNeedleSttAdapter>();
    auto llm = std::make_unique<ubvy::LlamaCppLlmAdapter>();
    std::unique_ptr<ubvy::ITtsEngine> tts;
    if (legacy_matcha) {
        tts = std::make_unique<ubvy::MatchaVocosOrtAdapter>();
    } else {
        auto pt = std::make_unique<ubvy::PhononTtsAdapter>();
        tts = std::move(pt);
    }

    ubvy::UbvyRuntimeEngine engine(cfg, std::move(stt), std::move(llm), std::move(tts));
    if (!engine.initialize()) {
        std::cerr << "UbvyRuntimeEngine::initialize() failed!\n";
        return 1;
    }
    if (!legacy_matcha && phonon_quant == "q4k") {
        ubvy::TtsConfig q4_cfg{};
        q4_cfg.phonon_model_dir = phonon_dir;
        q4_cfg.phonon_voice = phonon_voice;
        q4_cfg.phonon_quant = "q4k";
        q4_cfg.vocab_json_path = vocab_path;
        q4_cfg.lexicon_json_path = lex_path;
        q4_cfg.rayon_num_threads = 2;
        if (!engine.tts_engine()->load(q4_cfg)) {
            std::cerr << "Failed to reload Phonon in q4k mode\n";
            return 1;
        }
    }
    const MemSnap mem_loaded = read_proc_mem();

    // Direct native component check on clean & noisy 8 kHz AMR-NB WAV -> STT -> ITN -> DNC -> LLM
    struct ClipResult {
        std::string name;
        std::string stt_raw;
        std::string stt_itn;
        double stt_ms = 0.0;
        bool dnc_fired = false;
        std::string llm_out;
        double llm_ttft_ms = 0.0;
        double llm_tok_s = 0.0;
        double tts_ms = 0.0;
        size_t tts_samples = 0;
        float p_drop = 0.0f;
    };
    std::vector<ClipResult> clip_results;
    const std::vector<std::pair<std::string, std::string>> clips = {
        {"amr_8k_indicvoices", "../artifacts/e2e_replay/amr_8k_iv.wav"},
        {"humynlabs_hinglish", "../artifacts/e2e_replay/humyn_003.wav"},
        {"clean_indicvoices", "../artifacts/e2e_replay/clean_iv.wav"},
    };
    for (const auto& [cname, cpath] : clips) {
        const auto pcm = read_wav_pcm16(cpath);
        if (pcm.empty()) {
            std::cerr << "Missing replay WAV: " << cpath << "\n";
            continue;
        }
        ClipResult cr{};
        cr.name = cname;
        const int64_t ts0 = ubvy::monotonic_now_ns();
        const auto sres = engine.stt_engine()->transcribe(pcm.data(), pcm.size(), 16000);
        const int64_t ts1 = ubvy::monotonic_now_ns();
        cr.stt_ms = static_cast<double>(ts1 - ts0) / 1e6;
        cr.stt_raw = sres.raw_text;
        cr.stt_itn = sres.itn_text;

        const std::string caller_txt = sres.itn_text.empty() ? sres.raw_text : sres.itn_text;
        const auto dnc = engine.guardrails().dnc.detect(caller_txt);
        cr.dnc_fired = dnc.triggered;
        if (dnc.triggered) {
            cr.llm_out = "[DNC-INTERLOCK] [ACTION: DNC]";
        } else {
            const std::string prompt =
                "<bos><start_of_turn>user\n" + engine.facts_header() +
                " [STAGE: PITCH] [CALLER|EMOTION=neutral] " +
                caller_txt + "<end_of_turn>\n<start_of_turn>model\n";
            const auto lres = engine.llm_engine()->generate(prompt);
            cr.llm_out = lres.full_text;
            cr.llm_ttft_ms = lres.ttft_ms;
            cr.llm_tok_s = lres.decode_tok_per_s;
            cr.p_drop = lres.p_drop;
            if (lres.ok && !lres.spoken_reply.empty()) {
                const int64_t tt0 = ubvy::monotonic_now_ns();
                const auto chunk = engine.tts_engine()->synthesize_clause(lres.spoken_reply, lres.tone);
                const int64_t tt1 = ubvy::monotonic_now_ns();
                cr.tts_ms = static_cast<double>(tt1 - tt0) / 1e6;
                cr.tts_samples = chunk.pcm.size();
                if (chunk.ok && !chunk.pcm.empty() && cname == "humynlabs_hinglish") {
                    std::string clip_wav = out_wav;
                    const size_t dot = clip_wav.rfind('.');
                    if (dot != std::string::npos) {
                        clip_wav.insert(dot, "_humyn_clip");
                    } else {
                        clip_wav += "_humyn_clip.wav";
                    }
                    write_wav_pcm16(clip_wav, chunk.pcm, 16000);
                }
            }
        }
        clip_results.push_back(std::move(cr));
    }

    // Live 2-core daemon streaming replay: pace noisy 8 kHz AMR-NB WAV frames in 10 ms real-time ticks + trailing silence
    bool daemon_turn_ok = false;
    double daemon_stt_ms = 0.0;
    double daemon_llm_ms = 0.0;
    double daemon_llm_total_ms = 0.0;
    double daemon_clause1_ms = 0.0;
    double daemon_tts_first_ms = 0.0;
    double daemon_tts_done_ms = 0.0;
    double daemon_ttfa_ms = 0.0;
    int overlap_count = 0;
    int underrun_count = 0;
    size_t tx_samples = 0;
    std::vector<int16_t> streamed_tx_pcm;

    if (engine.start()) {
        auto rx = read_wav_pcm16("../artifacts/e2e_replay/amr_8k_iv.wav");
        rx.resize(rx.size() + 24000, 0);  // 1.5 s trailing silence ensures early-silence + EOU fire cleanly even on hold_turn

        std::atomic<bool> rx_done{false};
        std::atomic<bool> turn_done{false};
        std::thread tx_consumer([&]() {
            int16_t buf[320];
            bool started = false;
            auto next_play = std::chrono::steady_clock::now();
            while (true) {
                const size_t got = engine.pop_tx_pcm(buf, 320);
                if (got > 0) {
                    if (!started) {
                        started = true;
                        next_play = std::chrono::steady_clock::now();
                    }
                    streamed_tx_pcm.insert(streamed_tx_pcm.end(), buf, buf + got);
                    next_play += std::chrono::milliseconds(20);
                    std::this_thread::sleep_until(next_play);
                } else {
                    if (turn_done.load(std::memory_order_acquire) && engine.tx_available() == 0) {
                        break;
                    }
                    if (started && !turn_done.load(std::memory_order_acquire)) {
                        underrun_count += 1;
                        next_play += std::chrono::milliseconds(20);
                        std::this_thread::sleep_until(next_play);
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                }
            }
        });

        auto next_rx = std::chrono::steady_clock::now();
        ubvy_turn_telemetry_t tel{};
        for (size_t off = 0; off < rx.size(); off += 160) {
            engine.push_rx_pcm(rx.data() + off, std::min<size_t>(160, rx.size() - off));
            next_rx += std::chrono::milliseconds(10);
            std::this_thread::sleep_until(next_rx);
            if (!daemon_turn_ok && engine.poll_telemetry(tel)) {
                daemon_turn_ok = true;
            }
        }
        rx_done.store(true, std::memory_order_release);

        for (int w = 0; w < 400 && !daemon_turn_ok; ++w) {
            if (engine.poll_telemetry(tel)) {
                daemon_turn_ok = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (daemon_turn_ok) {
            // Poll once more in case an intermediate pre-TTS telemetry snapshot arrived before final turn telemetry
            ubvy_turn_telemetry_t latest{};
            for (int w = 0; w < 400; ++w) {
                if (engine.poll_telemetry(latest)) {
                    tel = latest;
                }
                if (tel.t_tx_audio_played_ns > 0 && tel.t_tts_done_ns > 0) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            auto rel_ms = [&](int64_t t) -> double {
                return (t > tel.t_vad_eou_ns && tel.t_vad_eou_ns > 0)
                           ? static_cast<double>(t - tel.t_vad_eou_ns) / 1e6
                           : 0.0;
            };
            daemon_stt_ms = rel_ms(tel.t_stt_done_ns);
            daemon_llm_ms = static_cast<double>(tel.t_llm_first_tok_ns - tel.t_stt_done_ns) / 1e6;
            daemon_llm_total_ms = rel_ms(tel.t_llm_first_tok_ns);
            daemon_clause1_ms = rel_ms(tel.t_llm_first_clause_ns);
            daemon_tts_first_ms = rel_ms(tel.t_tts_first_chunk_ns);
            daemon_tts_done_ms = rel_ms(tel.t_tts_done_ns);
            daemon_ttfa_ms = rel_ms(tel.t_tx_audio_played_ns);
            overlap_count = static_cast<int>(tel.llm_tts_overlap_count);
        }
        turn_done.store(true, std::memory_order_release);
        tx_consumer.join();
        tx_samples = streamed_tx_pcm.size();
        if (!streamed_tx_pcm.empty()) {
            write_wav_pcm16(out_wav, streamed_tx_pcm, 16000);
        }
        engine.stop();
    }

    const MemSnap mem_after = read_proc_mem();

    std::ofstream out(out_json);
    out << "{\n"
        << "  \"stt_model\": \"" << stt_cact << "\",\n"
        << "  \"llm_model\": \"" << llm_gguf << "\",\n"
        << "  \"tts_backend\": \"" << (legacy_matcha ? "legacy_matcha_hifigan" : "phonon_40m_hi") << "\",\n"
        << "  \"phonon_model_dir\": \"" << phonon_dir << "\",\n"
        << "  \"phonon_voice\": \"" << phonon_voice << "\",\n"
        << "  \"phonon_quant\": \"" << phonon_quant << "\",\n"
        << "  \"out_wav\": \"" << out_wav << "\",\n"
        << "  \"memory_combined_3_models\": {\n"
        << "    \"vm_rss_mb_loaded\": " << mem_loaded.vm_rss_mb << ",\n"
        << "    \"pss_mb_loaded\": " << mem_loaded.pss_mb << ",\n"
        << "    \"vm_rss_mb_peak_post_replay\": " << mem_after.vm_rss_mb << ",\n"
        << "    \"pss_mb_peak_post_replay\": " << mem_after.pss_mb << "\n"
        << "  },\n"
        << "  \"daemon_two_core_replay\": {\n"
        << "    \"turn_completed\": " << (daemon_turn_ok ? "true" : "false") << ",\n"
        << "    \"vad_eou_to_stt_done_ms\": " << daemon_stt_ms << ",\n"
        << "    \"stt_done_to_llm_first_tok_ms\": " << daemon_llm_ms << ",\n"
        << "    \"vad_eou_to_llm_first_tok_ms\": " << daemon_llm_total_ms << ",\n"
        << "    \"vad_eou_to_llm_first_clause_ms\": " << daemon_clause1_ms << ",\n"
        << "    \"vad_eou_to_tts_first_chunk_ms\": " << daemon_tts_first_ms << ",\n"
        << "    \"vad_eou_to_tts_done_ms\": " << daemon_tts_done_ms << ",\n"
        << "    \"vad_eou_to_tx_played_ms\": " << daemon_ttfa_ms << ",\n"
        << "    \"underrun_count\": " << underrun_count << ",\n"
        << "    \"llm_tts_overlap_count\": " << overlap_count << ",\n"
        << "    \"tx_samples_generated\": " << tx_samples << "\n"
        << "  },\n"
        << "  \"clip_replays\": [\n";
    for (size_t i = 0; i < clip_results.size(); ++i) {
        const auto& c = clip_results[i];
        out << "    {\n"
            << "      \"name\": \"" << c.name << "\",\n"
            << "      \"stt_ms\": " << c.stt_ms << ",\n"
            << "      \"stt_raw\": \"" << json_esc(c.stt_raw) << "\",\n"
            << "      \"stt_itn\": \"" << json_esc(c.stt_itn) << "\",\n"
            << "      \"dnc_fired\": " << (c.dnc_fired ? "true" : "false") << ",\n"
            << "      \"llm_ttft_ms\": " << c.llm_ttft_ms << ",\n"
            << "      \"llm_tok_per_s\": " << c.llm_tok_s << ",\n"
            << "      \"tts_ms\": " << c.tts_ms << ",\n"
            << "      \"tts_samples\": " << c.tts_samples << ",\n"
            << "      \"p_drop\": " << c.p_drop << ",\n"
            << "      \"llm_out\": \"" << json_esc(c.llm_out) << "\"\n"
            << "    }" << (i + 1 < clip_results.size() ? "," : "") << "\n";
    }
    out << "  ]\n}\n";
    out.close();

    std::cout << "E2E Replay complete! Combined VmRSS=" << mem_after.vm_rss_mb
              << " MB (PSS=" << mem_after.pss_mb << " MB), daemon_turn_ok=" << daemon_turn_ok
              << ", stt_ms=" << daemon_stt_ms
              << ", clause1_ms=" << daemon_clause1_ms
              << ", ttfa_ms=" << daemon_ttfa_ms
              << ", tts_done_ms=" << daemon_tts_done_ms
              << ", underruns=" << underrun_count << "\n";
    return daemon_turn_ok ? 0 : 2;
}
