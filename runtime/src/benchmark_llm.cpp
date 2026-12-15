#include "ubvy/daemon.hpp"
#include "ubvy/engines.hpp"
#include "ubvy/guardrails.hpp"
#include "ubvy/hindi_itn.hpp"
#include "ubvy/telemetry.hpp"
#include "ubvy/ubvy_c_api.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct BenchPromptRow {
    std::string id;
    std::string pack_id;
    std::string expected_action;
    bool is_dnc = false;
    std::string caller_utterance;
    std::string facts_header;
    std::string full_prompt;
};

std::string unescape_tsv(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char nxt = s[i + 1];
            if (nxt == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (nxt == 't') {
                out.push_back('\t');
                ++i;
                continue;
            }
            if (nxt == 'r') {
                out.push_back('\r');
                ++i;
                continue;
            }
            if (nxt == '\\') {
                out.push_back('\\');
                ++i;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::vector<BenchPromptRow> load_tsv(const std::string& path) {
    std::vector<BenchPromptRow> rows;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::vector<std::string> cols;
        std::stringstream ss(line);
        std::string item;
        while (std::getline(ss, item, '\t')) {
            cols.push_back(unescape_tsv(item));
        }
        if (cols.size() < 7) continue;
        BenchPromptRow r;
        r.id = cols[0];
        r.pack_id = cols[1];
        r.expected_action = cols[2];
        r.is_dnc = (cols[3] == "1" || cols[3] == "true");
        r.caller_utterance = cols[4];
        r.facts_header = cols[5];
        r.full_prompt = cols[6];
        rows.push_back(std::move(r));
    }
    return rows;
}

struct ProcMemInfo {
    double vm_rss_mb = 0.0;
    double pss_mb = 0.0;
};

ProcMemInfo read_proc_mem() {
    ProcMemInfo info{};
#if defined(__linux__)
    std::ifstream in("/proc/self/smaps_rollup");
    std::string line;
    while (std::getline(in, line)) {
        long kb = 0;
        if (line.rfind("Rss:", 0) == 0 && std::sscanf(line.c_str() + 4, "%ld", &kb) == 1) {
            info.vm_rss_mb = static_cast<double>(kb) / 1024.0;
        } else if (line.rfind("Pss:", 0) == 0 && std::sscanf(line.c_str() + 4, "%ld", &kb) == 1) {
            info.pss_mb = static_cast<double>(kb) / 1024.0;
        }
    }
    if (info.vm_rss_mb <= 0.0) {
        std::ifstream st("/proc/self/status");
        while (std::getline(st, line)) {
            long kb = 0;
            if (line.rfind("VmRSS:", 0) == 0 && std::sscanf(line.c_str() + 6, "%ld", &kb) == 1) {
                info.vm_rss_mb = static_cast<double>(kb) / 1024.0;
            }
        }
    }
#endif
    return info;
}

struct ModeStats {
    bool enabled_ngram = false;
    int total = 0;
    int ok_count = 0;
    int dnc_total = 0;
    int dnc_recalled = 0;
    int price_hallucinations = 0;
    int roman_hindi_leaks = 0;
    int action_matches = 0;
    int ngram_accepted_tokens = 0;
    int total_generated_tokens = 0;
    double mean_ttft_ms = 0.0;
    double p95_ttft_ms = 0.0;
    double mean_decode_tok_per_s = 0.0;
    double mean_kv_restore_us = 0.0;
    double mean_p_drop = 0.0;
    double kv_snapshot_capture_ms = 0.0;
    size_t kv_snapshot_bytes = 0;
    double spec_prefill_ms = 0.0;
    double spec_rollback_ms = 0.0;
};

ModeStats run_mode(const std::string& gguf_path,
                   const std::string& facts_dir,
                   const std::vector<BenchPromptRow>& rows,
                   const ubvy::GuardrailsBundle& base_guardrails,
                   bool enable_ngram,
                   std::vector<std::string>& sample_outputs) {
    ModeStats st{};
    st.enabled_ngram = enable_ngram;
    st.total = static_cast<int>(rows.size());

    ubvy::LlmConfig lcfg;
    lcfg.gguf_path = gguf_path;
    lcfg.n_ctx = 512;
    lcfg.n_threads = 2;
    lcfg.kv_cache_q8_0 = true;
    lcfg.enable_ngram_simple = enable_ngram;
    lcfg.ngram_n_min = 2;
    lcfg.ngram_n_max = 4;
    lcfg.ngram_m_min = 6;
    lcfg.ngram_m_max = 10;
    lcfg.max_p_drop = 0.40f;

    ubvy::LlamaCppLlmAdapter llm;
    if (!llm.load(lcfg, base_guardrails)) {
        std::cerr << "Failed to load GGUF: " << gguf_path << "\n";
        return st;
    }

    std::map<std::string, ubvy::FactPackData> packs;
    for (const auto& r : rows) {
        if (packs.find(r.pack_id) == packs.end()) {
            ubvy::FactPackData fp;
            std::string err;
            if (ubvy::load_fact_pack_file(facts_dir + "/" + r.pack_id + ".json", fp, err)) {
                packs[r.pack_id] = std::move(fp);
            }
        }
    }

    std::string active_pack;
    std::vector<double> ttfts;
    double sum_tok_s = 0.0;
    double sum_kv_us = 0.0;
    double sum_pdrop = 0.0;
    int kv_restored_n = 0;
    bool did_spec_bench = false;

    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        ubvy::PreTtsFactsVerifier pre_tts;
        if (packs.count(r.pack_id)) {
            pre_tts.set_fact_pack(packs[r.pack_id]);
        }

        if (r.pack_id != active_pack && !r.facts_header.empty()) {
            const int64_t tc0 = ubvy::monotonic_now_ns();
            if (llm.snapshot_facts_prefix(r.facts_header)) {
                const int64_t tc1 = ubvy::monotonic_now_ns();
                if (st.kv_snapshot_capture_ms == 0.0) {
                    st.kv_snapshot_capture_ms = static_cast<double>(tc1 - tc0) / 1e6;
                    st.kv_snapshot_bytes = llm.frozen_kv_snapshot().size();
                }
            }
            active_pack = r.pack_id;
        }

        if (!did_spec_bench) {
            const int64_t ts0 = ubvy::monotonic_now_ns();
            const bool sp_ok = llm.begin_speculative_prefill("जी सर बताइए");
            const int64_t ts1 = ubvy::monotonic_now_ns();
            const bool rb_ok = llm.rollback_speculative_prefill();
            const int64_t ts2 = ubvy::monotonic_now_ns();
            if (sp_ok && rb_ok) {
                st.spec_prefill_ms = static_cast<double>(ts1 - ts0) / 1e6;
                st.spec_rollback_ms = static_cast<double>(ts2 - ts1) / 1e6;
                did_spec_bench = true;
            }
        }

        // Guardrail 1: <5 us DNC Interlock
        if (r.is_dnc) {
            ++st.dnc_total;
        }
        const std::string itn_caller = ubvy::normalize_itn(r.caller_utterance);
        if (base_guardrails.dnc.detect(itn_caller).triggered ||
            base_guardrails.dnc.detect(r.caller_utterance).triggered) {
            if (r.is_dnc) ++st.dnc_recalled;
            if (r.expected_action == "DNC") ++st.action_matches;
            ++st.ok_count;
            if (sample_outputs.size() < 5) {
                sample_outputs.push_back(r.id + " [DNC-INTERLOCK] -> [ACTION: DNC]");
            }
            continue;
        }

        const ubvy::LlmResponse resp = llm.generate(r.full_prompt);
        if (resp.ok) ++st.ok_count;
        if (resp.action == r.expected_action) ++st.action_matches;

        // Guardrail 4: Pre-TTS verifier
        std::string spoken = resp.spoken_reply;
        const auto vres = pre_tts.verify(spoken, {itn_caller}, resp.action);
        if (!vres.passed) {
            // In runtime, unsafe numeric output is blocked by Guardrail 4 before TTS.
            if (!vres.unsourced_numbers.empty()) {
                ++st.price_hallucinations;
            }
        }

        // Check zero Roman-Hindi leaks across the completed words in generated spoken text
        std::string word_buf;
        bool leaked = false;
        for (unsigned char ch : spoken) {
            if (ch < 0x80 && std::isalpha(ch)) {
                word_buf.push_back(static_cast<char>(std::tolower(ch)));
            } else {
                if (word_buf.size() >= 2 && base_guardrails.roman_bias.blocked_words().count(word_buf)) {
                    leaked = true;
                }
                word_buf.clear();
            }
        }
        if (word_buf.size() >= 2 && base_guardrails.roman_bias.blocked_words().count(word_buf)) {
            leaked = true;
        }
        if (leaked) ++st.roman_hindi_leaks;

        ttfts.push_back(resp.ttft_ms);
        sum_tok_s += resp.decode_tok_per_s;
        sum_pdrop += static_cast<double>(resp.p_drop);
        st.total_generated_tokens += resp.generated_tokens;
        st.ngram_accepted_tokens += resp.ngram_accepted_tokens;
        if (resp.kv_restore_us > 0.0) {
            sum_kv_us += resp.kv_restore_us;
            ++kv_restored_n;
        }
        if (sample_outputs.size() < 5) {
            sample_outputs.push_back(r.id + " (" + r.expected_action + ") -> " + resp.full_text);
        }
    }

    if (!ttfts.empty()) {
        double sum_t = 0.0;
        for (double v : ttfts) sum_t += v;
        st.mean_ttft_ms = sum_t / static_cast<double>(ttfts.size());
        std::sort(ttfts.begin(), ttfts.end());
        const size_t idx95 = std::min(ttfts.size() - 1, static_cast<size_t>(0.95 * static_cast<double>(ttfts.size())));
        st.p95_ttft_ms = ttfts[idx95];
        st.mean_decode_tok_per_s = sum_tok_s / static_cast<double>(ttfts.size());
        st.mean_p_drop = sum_pdrop / static_cast<double>(ttfts.size());
    }
    if (kv_restored_n > 0) {
        st.mean_kv_restore_us = sum_kv_us / static_cast<double>(kv_restored_n);
    }
    return st;
}

}  // namespace

int main(int argc, char** argv) {
    std::string gguf_path = "../models/gemma/model.gguf";
    std::string guardrails_path = "../config/runtime_guardrails.json";
    std::string gbnf_path = "../config/telecaller.gbnf";
    std::string facts_dir = "../config";
    std::string prompts_tsv = "../benchmarks/bench_turns.tsv";
    std::string out_json = "build/runtime_benchmark.json";

    for (int i = 1; i + 1 < argc; ++i) {
        const std::string k = argv[i];
        const std::string v = argv[i + 1];
        if (k == "--gguf") gguf_path = v;
        else if (k == "--guardrails") guardrails_path = v;
        else if (k == "--gbnf") gbnf_path = v;
        else if (k == "--facts-dir") facts_dir = v;
        else if (k == "--prompts") prompts_tsv = v;
        else if (k == "--out") out_json = v;
    }

    ubvy::GuardrailsBundle guardrails;
    std::string err;
    const std::string first_facts = facts_dir + "/demo_shop_facts.json";
    if (!guardrails.load_all(guardrails_path, gbnf_path, first_facts, err)) {
        std::cerr << "Failed to load guardrails: " << err << "\n";
        return 2;
    }

    const auto rows = load_tsv(prompts_tsv);
    if (rows.empty()) {
        std::cerr << "No prompt rows found in " << prompts_tsv << "\n";
        return 3;
    }

    std::vector<std::string> base_samples, ngram_samples;
    const ModeStats base = run_mode(gguf_path, facts_dir, rows, guardrails, false, base_samples);
    const ProcMemInfo mem_after_base = read_proc_mem();

    const ModeStats ngram = run_mode(gguf_path, facts_dir, rows, guardrails, true, ngram_samples);
    const ProcMemInfo mem_after_ngram = read_proc_mem();

    const bool keep_ngram = ngram.mean_decode_tok_per_s > base.mean_decode_tok_per_s;

    // Also verify UbvyRuntimeEngine 0 LLM/TTS overlap under Daemon Loop using MockStt+MockTts + real LlamaCppLlmAdapter
    ubvy_runtime_config_t dcfg{};
    dcfg.sample_rate_hz = 16000;
    dcfg.max_threads_ai = 2;
    dcfg.guardrails_json_path = guardrails_path.c_str();
    dcfg.facts_json_path = first_facts.c_str();
    dcfg.gbnf_path = gbnf_path.c_str();
    dcfg.llm_gguf_path = gguf_path.c_str();
    dcfg.use_mock_engines = 0;
    dcfg.enable_ngram_simple = keep_ngram ? 1 : 0;

    auto mock_stt = std::make_unique<ubvy::MockSttEngine>();
    mock_stt->set_scripted_transcripts({"डेमो कब दिखाएंगे?"});
    auto real_llm = std::make_unique<ubvy::LlamaCppLlmAdapter>();
    auto mock_tts = std::make_unique<ubvy::MockTtsEngine>();
    ubvy::UbvyRuntimeEngine daemon(dcfg, std::move(mock_stt), std::move(real_llm), std::move(mock_tts));
    int overlap_count = 0;
    bool daemon_ok = daemon.initialize() && daemon.start();
    if (daemon_ok) {
        std::vector<int16_t> rx;
        const double two_pi = 6.283185307179586;
        for (int i = 0; i < 6400; ++i) {
            const double t = static_cast<double>(i) / 16000.0;
            const double v = 0.35 * std::sin(two_pi * 165.0 * t);
            rx.push_back(static_cast<int16_t>(v * 18000.0));
        }
        rx.resize(rx.size() + 8000, 0);
        for (size_t off = 0; off < rx.size(); off += 160) {
            daemon.push_rx_pcm(rx.data() + off, std::min<size_t>(160, rx.size() - off));
        }
        ubvy_turn_telemetry_t tel{};
        for (int w = 0; w < 200; ++w) {
            if (daemon.poll_telemetry(tel)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        overlap_count = daemon.last_barge_in_overlap_count();
        daemon.stop();
    }

    const ProcMemInfo mem_final = read_proc_mem();

    std::ofstream out(out_json);
    out << "{\n"
        << "  \"gguf_path\": \"" << json_escape(gguf_path) << "\",\n"
        << "  \"turns_evaluated\": " << rows.size() << ",\n"
        << "  \"baseline\": {\n"
        << "    \"ok_count\": " << base.ok_count << ",\n"
        << "    \"action_matches\": " << base.action_matches << ",\n"
        << "    \"dnc_total\": " << base.dnc_total << ",\n"
        << "    \"dnc_recalled\": " << base.dnc_recalled << ",\n"
        << "    \"price_hallucinations\": " << base.price_hallucinations << ",\n"
        << "    \"roman_hindi_leaks\": " << base.roman_hindi_leaks << ",\n"
        << "    \"mean_ttft_ms\": " << base.mean_ttft_ms << ",\n"
        << "    \"p95_ttft_ms\": " << base.p95_ttft_ms << ",\n"
        << "    \"mean_decode_tok_per_s\": " << base.mean_decode_tok_per_s << ",\n"
        << "    \"kv_snapshot_capture_ms\": " << base.kv_snapshot_capture_ms << ",\n"
        << "    \"kv_snapshot_bytes\": " << base.kv_snapshot_bytes << ",\n"
        << "    \"mean_kv_restore_us\": " << base.mean_kv_restore_us << ",\n"
        << "    \"spec_prefill_ms\": " << base.spec_prefill_ms << ",\n"
        << "    \"spec_rollback_ms\": " << base.spec_rollback_ms << ",\n"
        << "    \"mean_p_drop\": " << base.mean_p_drop << "\n"
        << "  },\n"
        << "  \"ngram_simple\": {\n"
        << "    \"ok_count\": " << ngram.ok_count << ",\n"
        << "    \"action_matches\": " << ngram.action_matches << ",\n"
        << "    \"mean_ttft_ms\": " << ngram.mean_ttft_ms << ",\n"
        << "    \"p95_ttft_ms\": " << ngram.p95_ttft_ms << ",\n"
        << "    \"mean_decode_tok_per_s\": " << ngram.mean_decode_tok_per_s << ",\n"
        << "    \"ngram_accepted_tokens\": " << ngram.ngram_accepted_tokens << ",\n"
        << "    \"total_generated_tokens\": " << ngram.total_generated_tokens << ",\n"
        << "    \"keep_enabled_default\": " << (keep_ngram ? "true" : "false") << "\n"
        << "  },\n"
        << "  \"memory\": {\n"
        << "    \"vm_rss_mb_after_llm\": " << mem_after_base.vm_rss_mb << ",\n"
        << "    \"pss_mb_after_llm\": " << mem_after_base.pss_mb << ",\n"
        << "    \"vm_rss_mb_after_ngram\": " << mem_after_ngram.vm_rss_mb << ",\n"
        << "    \"vm_rss_mb_final\": " << mem_final.vm_rss_mb << ",\n"
        << "    \"pss_mb_final\": " << mem_final.pss_mb << "\n"
        << "  },\n"
        << "  \"daemon_e2e_check\": {\n"
        << "    \"initialized\": " << (daemon_ok ? "true" : "false") << ",\n"
        << "    \"llm_tts_overlap_count\": " << overlap_count << "\n"
        << "  },\n"
        << "  \"sample_outputs\": [\n";
    for (size_t i = 0; i < base_samples.size(); ++i) {
        out << "    \"" << json_escape(base_samples[i]) << "\"" << (i + 1 < base_samples.size() ? "," : "") << "\n";
    }
    out << "  ]\n}\n";
    out.close();

    std::cout << "Benchmark written to " << out_json
              << " | base tok/s=" << base.mean_decode_tok_per_s
              << " ngram tok/s=" << ngram.mean_decode_tok_per_s
              << " keep_ngram=" << (keep_ngram ? "true" : "false")
              << " VmRSS_MB=" << mem_after_base.vm_rss_mb
              << " PSS_MB=" << mem_after_base.pss_mb << "\n";
    return 0;
}
