#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "ubvy/audio_dsp.hpp"
#include "ubvy/daemon.hpp"
#include "ubvy/dual_ipa_g2p.hpp"
#include "ubvy/engines.hpp"
#include "ubvy/guardrails.hpp"
#include "ubvy/hindi_itn.hpp"
#include "ubvy/matcha_frontend.hpp"
#include "ubvy/spsc_ring.hpp"
#include "ubvy/telemetry.hpp"
#include "ubvy/ubvy_c_api.h"

namespace {

int g_tests_passed = 0;

#define EXPECT_TRUE(cond)                                                              \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] " << #cond << "\n"; \
            std::exit(1);                                                              \
        }                                                                              \
    } while (0)

#define RUN_TEST(fn)                                    \
    do {                                                \
        fn();                                           \
        ++g_tests_passed;                               \
        std::cout << "PASS " << #fn << "\n";            \
    } while (0)

void test_spsc_rings_and_bargein_flush() {
    auto rx = std::make_unique<ubvy::RxRingBuffer>();
    auto tx = std::make_unique<ubvy::TxRingBuffer>();
    EXPECT_TRUE(ubvy::RxRingBuffer::kByteSize == 960u * 1024u);
    EXPECT_TRUE(ubvy::TxRingBuffer::kByteSize == 256u * 1024u);
    EXPECT_TRUE(rx->capacity() == 491519);  // 491520 - 1 SPSC sentinel (960 KB s16le)
    EXPECT_TRUE(tx->capacity() == 131071);  // 131072 - 1 SPSC sentinel (256 KB s16le)

    std::vector<int16_t> samples(1600, 12000);
    EXPECT_TRUE(tx->push(samples.data(), samples.size()) == 1600);
    EXPECT_TRUE(tx->available_read() == 1600);

    std::vector<int16_t> fade(ubvy::kBargeInFadeSamples, 0);
    const auto t0 = ubvy::monotonic_now_ns();
    const size_t flushed = tx->barge_in_fade_and_flush(fade.data(), fade.size());
    const auto t1 = ubvy::monotonic_now_ns();
    const double flush_ms = static_cast<double>(t1 - t0) / 1e6;
    EXPECT_TRUE(flushed == 1600 - ubvy::kBargeInFadeSamples);
    EXPECT_TRUE(fade.front() > fade.back());
    EXPECT_TRUE(fade.back() <= 200);
    EXPECT_TRUE(tx->available_read() == 0);
    EXPECT_TRUE(flush_ms < 25.0);
}

void test_clause_stitcher_and_slope() {
    // 1. Discontinuous phase signals whose naive jump would cause huge |dx/dt|.
    std::vector<int16_t> a(480, 0);
    std::vector<int16_t> b(480, 0);
    constexpr double two_pi = 6.283185307179586;
    double natural_max_slope = 0.0;
    for (size_t i = 0; i < 480; ++i) {
        a[i] = static_cast<int16_t>(12000.0 * std::cos(two_pi * 250.0 * static_cast<double>(i) / 16000.0));
        b[i] = static_cast<int16_t>(12000.0 * std::cos(two_pi * 250.0 * static_cast<double>(i) / 16000.0 + 3.1415926));
        if (i > 0) {
            natural_max_slope = std::max(natural_max_slope, std::abs(static_cast<double>(a[i] - a[i - 1])));
        }
    }

    std::vector<int16_t> out = a;
    ubvy::ClauseStitcher::append_clause_crossfade(out, b);
    EXPECT_TRUE(out.size() == a.size() + b.size() - ubvy::kCrossfadeSamples);

    double seam_max_slope = 0.0;
    for (size_t i = a.size() - ubvy::kCrossfadeSamples + 1; i < a.size(); ++i) {
        seam_max_slope = std::max(seam_max_slope, std::abs(static_cast<double>(out[i] - out[i - 1])));
    }
    EXPECT_TRUE(seam_max_slope <= natural_max_slope * 1.2 + 5.0);

    // 2. Comfort prime, breath gap (-58 dBFS), pre-hangup drain constants.
    EXPECT_TRUE(ubvy::kComfortPrimeSamples == 360);      // 22.5 ms
    EXPECT_TRUE(ubvy::kBreathGapSamples == 2400);        // 150 ms
    EXPECT_TRUE(ubvy::kPreHangupDrainSamples == 3840);   // 240 ms
    std::vector<int16_t> prime;
    std::vector<int16_t> gap;
    std::vector<int16_t> drain;
    ubvy::ClauseStitcher::append_comfort_prime(prime);
    ubvy::ClauseStitcher::append_breath_gap(gap);
    ubvy::ClauseStitcher::append_pre_hangup_drain(drain);
    EXPECT_TRUE(prime.size() == ubvy::kComfortPrimeSamples);
    EXPECT_TRUE(gap.size() == ubvy::kBreathGapSamples);
    EXPECT_TRUE(drain.size() == ubvy::kPreHangupDrainSamples);
    double sum_sq = 0.0;
    for (int16_t s : gap) sum_sq += static_cast<double>(s) * static_cast<double>(s);
    const double rms = std::sqrt(sum_sq / static_cast<double>(gap.size())) / 32768.0;
    const double dbfs = 20.0 * std::log10(std::max(rms, 1e-9));
    EXPECT_TRUE(dbfs < -50.0);
}

void test_guardrails_all_four_real_files() {
    ubvy::GuardrailsBundle gr;
    std::string err;
    const bool ok = gr.load_all(
        "../config/runtime_guardrails.json",
        "../config/telecaller.gbnf",
        "../config/demo_shop_facts.json",
        err);
    EXPECT_TRUE(ok);

    // Guardrail 1: DNC Aho-Corasick (<5 us)
    EXPECT_TRUE(gr.dnc.detect("भाई मेरा नंबर हटा दो लिस्ट से").triggered);
    EXPECT_TRUE(gr.dnc.detect("Please put me on DNC, stop calling").triggered);
    EXPECT_TRUE(gr.dnc.detect("दोबारा कॉल मत करना").triggered);
    EXPECT_TRUE(!gr.dnc.detect("WhatsApp पे brochure send कर दो सर").triggered);

    const auto bench0 = std::chrono::steady_clock::now();
    volatile bool dummy = false;
    for (int i = 0; i < 1000; ++i) {
        dummy = gr.dnc.detect("जी ठीक है कल साढ़े चार बजे डेमो रख लेते हैं").triggered;
    }
    (void)dummy;
    const double avg_dnc_us =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - bench0).count() / 1000.0;
    EXPECT_TRUE(avg_dnc_us < 5.0);

    // Guardrail 2: Expanded Roman-Hindi blocked IDs (>=105; 168 with blocklist expansion)
    EXPECT_TRUE(gr.roman_bias.blocked_count() >= 105);
    const auto biases = gr.roman_bias.build_llama_biases(-1e9f);
    EXPECT_TRUE(biases.size() == gr.roman_bias.blocked_count());
    EXPECT_TRUE(biases[0].bias < -1e8f);

    // Guardrail 3: GBNF p_drop distortion check
    EXPECT_TRUE(gr.gbnf.raw_grammar().find("BOOK_DEMO") != std::string::npos);
    std::vector<float> good_logits = {5.0f, 1.0f, 0.0f};
    std::vector<uint8_t> good_mask = {1, 1, 0};
    EXPECT_TRUE(!gr.gbnf.evaluate_p_drop(good_logits, good_mask, 0.40f).trigger_fallback);

    std::vector<float> bad_logits = {0.0f, 5.0f, 5.0f};
    std::vector<uint8_t> bad_mask = {1, 0, 0};
    const auto drop = gr.gbnf.evaluate_p_drop(bad_logits, bad_mask, 0.40f);
    EXPECT_TRUE(drop.p_drop > 0.40f);
    EXPECT_TRUE(drop.trigger_fallback);

    // Guardrail 4: Pre-TTS [FACTS] numeric + TRAI 10:00-19:00 IST + forbidden_claims (<50 us)
    EXPECT_TRUE(gr.pre_tts.verify("सर ₹999 महीना और ₹0 setup fee है", {}, "CONTINUE").passed);
    EXPECT_TRUE(gr.pre_tts.verify("कल 15:30 IST पर कॉलबैक पक्का है", {}, "CALLBACK_PM").passed);
    EXPECT_TRUE(!gr.pre_tts.verify("सर ₹4999 स्पेशल डिस्काउंट दे दूँगा", {}, "CONTINUE").passed);
    EXPECT_TRUE(!gr.pre_tts.verify("रात 20:30 बजे कॉल करूँगा", {}, "CALLBACK_PM").passed);
    EXPECT_TRUE(!gr.pre_tts.verify("इसमें NABL accreditation शामिल है", {}, "CONTINUE").passed);

    const auto g4_t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 500; ++i) {
        auto r = gr.pre_tts.verify("सर 999 per month और 15 minute demo है", {}, "CONTINUE");
        EXPECT_TRUE(r.passed);
    }
    const double avg_g4_us =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - g4_t0).count() / 500.0;
    EXPECT_TRUE(avg_g4_us < 50.0);
}

void test_hindi_itn_and_speed() {
    EXPECT_TRUE(ubvy::normalize_itn("पैंतीस सौ") == "3500");
    EXPECT_TRUE(ubvy::normalize_itn("पैंतीस सौ रुपये") == "₹3500");
    EXPECT_TRUE(ubvy::normalize_itn("डेढ़") == "1.5");
    EXPECT_TRUE(ubvy::normalize_itn("डेढ़ लाख") == "150000");
    EXPECT_TRUE(ubvy::normalize_itn("साढ़े चार बजे") == "4:30 बजे");
    EXPECT_TRUE(ubvy::normalize_itn("पौने ग्यारह") == "10:45");

    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 500; ++i) {
        auto s = ubvy::normalize_itn("सर पैंतीस सौ रुपये महीने में साढ़े चार बजे demo मिलेगा");
        EXPECT_TRUE(!s.empty());
    }
    const double avg_us =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 500.0;
    EXPECT_TRUE(avg_us < 200.0);  // < 0.2 ms
}

void test_dual_ipa_g2p_and_prefix_schwa() {
    EXPECT_TRUE(!ubvy::MatchaG2pMetadata::has_espeak);
    EXPECT_TRUE(ubvy::MatchaG2pMetadata::sample_rate_hz == 16000);
    EXPECT_TRUE(ubvy::ipa_symbols().size() == 54);

    // Minimal pairs preserved
    EXPECT_TRUE(ubvy::devanagari_word_to_ipa("टाल").find("ʈ") != std::string::npos);
    EXPECT_TRUE(ubvy::devanagari_word_to_ipa("ताल").find("t̪") != std::string::npos);
    EXPECT_TRUE(ubvy::devanagari_word_to_ipa("डाल").find("ɖ") != std::string::npos);
    EXPECT_TRUE(ubvy::devanagari_word_to_ipa("दाल").find("d̪") != std::string::npos);

    // Morphological prefix schwa-deletion blocking: असमान -> əsəmɑːn (NOT əsmɑːn)
    const std::string asaman = ubvy::devanagari_word_to_ipa("असमान");
    EXPECT_TRUE(asaman.find("əsə") != std::string::npos);

    // Mixed Hinglish encoding
    const auto ids = ubvy::encode_ipa_ids("जी सर ₹6500 demo कल 4:30 बजे");
    EXPECT_TRUE(ids.size() > 6);
    EXPECT_TRUE(ids.front() == 1);  // <bos>
    EXPECT_TRUE(ids.back() == 2);   // <eos>
    for (int32_t id : ids) {
        EXPECT_TRUE(id >= 0 && id < 54);
    }
}

void test_vad_yin_wada_and_hinglish_endpointer() {
    ubvy::SileroVadV6 vad;
    EXPECT_TRUE(vad.load(""));
    EXPECT_TRUE(vad.mem_arena_disabled());
    EXPECT_TRUE(vad.mem_pattern_disabled());

    std::vector<int16_t> speech(640, 0);
    constexpr double two_pi = 6.283185307179586;
    for (size_t i = 0; i < speech.size(); ++i) {
        speech[i] = static_cast<int16_t>(10000.0 * std::sin(two_pi * 150.0 * static_cast<double>(i) / 16000.0));
    }
    // Warm 2 frames (64 ms onset) through hang_ema_
    vad.process_frame_512(speech.data());
    EXPECT_TRUE(vad.process_frame_512(speech.data()).is_speech);
    const float f0 = ubvy::YinAndWadaEstimator::estimate_f0_yin(speech.data(), speech.size());
    EXPECT_TRUE(f0 >= 140.0f && f0 <= 160.0f);

    // Speech-like peaked/intermittent envelope has higher WADA-SNR G than flat signal
    std::vector<int16_t> sparse_speech(640, 0);
    for (size_t i = 0; i < sparse_speech.size(); ++i) {
        const double env = (i % 160 < 40) ? 1.0 : 0.02;
        sparse_speech[i] = static_cast<int16_t>(
            env * 14000.0 * std::sin(two_pi * 150.0 * static_cast<double>(i) / 16000.0));
    }
    const float snr_sparse = ubvy::YinAndWadaEstimator::estimate_wada_snr_db(sparse_speech.data(), sparse_speech.size());
    const float snr_flat = ubvy::YinAndWadaEstimator::estimate_wada_snr_db(speech.data(), speech.size());
    EXPECT_TRUE(snr_sparse > snr_flat);
    EXPECT_TRUE(snr_sparse >= 15.0f && snr_sparse <= 35.0f);

    // Closed clause fast-fire (180-240 ms) vs connector hold (850-1150 ms) vs noisy 6.0 s cap
    ubvy::ProsodyFeatures pros{};
    pros.f0_hz = 150.0f;
    pros.wada_snr_db = 20.0f;
    EXPECT_TRUE(ubvy::HinglishEndpointer::evaluate(210, 800, pros, "जी ठीक है") ==
                ubvy::EndpointDecision::kFireEndOfTurn);

    EXPECT_TRUE(ubvy::HinglishEndpointer::evaluate(400, 1200, pros, "हाँ लेकिन") ==
                ubvy::EndpointDecision::kHoldTurn);
    EXPECT_TRUE(ubvy::HinglishEndpointer::evaluate(980, 1800, pros, "हाँ लेकिन") ==
                ubvy::EndpointDecision::kFireEndOfTurn);

    EXPECT_TRUE(ubvy::HinglishEndpointer::evaluate(100, 6000, pros, "हाँ लेकिन") ==
                ubvy::EndpointDecision::kFireEndOfTurn);
}

void test_end_to_end_two_core_loopback_and_telemetry() {
    const std::string tel_path = "build/test_telemetry.jsonl";
    std::remove(tel_path.c_str());

    ubvy_runtime_config_t cfg{};
    cfg.guardrails_json_path = "../config/runtime_guardrails.json";
    cfg.facts_json_path = "../config/demo_shop_facts.json";
    cfg.gbnf_path = "../config/telecaller.gbnf";
    cfg.telemetry_jsonl_path = tel_path.c_str();
    cfg.sample_rate_hz = 16000;
    cfg.max_threads_ai = 1;
    cfg.enable_ngram_simple = 0;
    cfg.use_mock_engines = 1;

    auto stt = std::make_unique<ubvy::MockSttEngine>();
    auto llm = std::make_unique<ubvy::MockLlmEngine>();
    auto tts = std::make_unique<ubvy::MockTtsEngine>();
    auto* stt_ptr = stt.get();
    auto* llm_ptr = llm.get();

    stt_ptr->set_scripted_transcripts({
        "हाँ पैंतीस सौ ठीक है, demo दिखा दीजिए",
        "अरे भाई मेरा नंबर हटा दो दोबारा मत करना",
    });
    llm_ptr->set_scripted_responses({
        "[TONE: warm] जी सर, ₹999 मासिक प्लान के साथ free 15 minute demo कल 15:30 बजे कर लेते हैं। क्या समय ठीक रहेगा? [ACTION: BOOK_DEMO]",
    });
    {
        std::string pt, pa, ps;
        std::vector<std::string> pc;
        ubvy::parse_llm_completion("[TONE: confident] जी सर, कैटलॉग भेज रहा हूँ। [ACTION: SEND_WA]", pt, pa, ps, pc);
        EXPECT_TRUE(pt == "confident");
        EXPECT_TRUE(pa == "SEND_WA");
        EXPECT_TRUE(ps == "जी सर, कैटलॉग भेज रहा हूँ।");
    }

    ubvy::UbvyRuntimeEngine engine(cfg, std::move(stt), std::move(llm), std::move(tts));
    EXPECT_TRUE(engine.initialize());
    EXPECT_TRUE(llm_ptr->has_kv_snapshot());
    EXPECT_TRUE(engine.start());

    auto push_speech_and_silence = [&]() {
        std::vector<int16_t> sp(512 * 8, 0);
        for (size_t i = 0; i < sp.size(); ++i) {
            sp[i] = static_cast<int16_t>(9000.0 * std::sin(6.283185307179586 * 155.0 * static_cast<double>(i) / 16000.0));
        }
        std::vector<int16_t> sil(512 * 10, 0);  // 320 ms silence -> triggers 210 ms fast-fire
        engine.push_rx_pcm(sp.data(), sp.size());
        engine.push_rx_pcm(sil.data(), sil.size());
    };

    // Turn 1: Valid Hinglish pitch
    push_speech_and_silence();
    ubvy_turn_telemetry_t t1{};
    bool got_t1 = false;
    for (int wait = 0; wait < 200; ++wait) {
        if (engine.poll_telemetry(t1)) {
            got_t1 = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(got_t1);
    EXPECT_TRUE(t1.llm_tts_overlap_count == 0);
    EXPECT_TRUE(t1.dnc_interlock_fired == 0);
    EXPECT_TRUE(t1.guardrail4_blocked == 0);
    EXPECT_TRUE(t1.t_speech_start_ns <= t1.t_vad_eou_ns);
    EXPECT_TRUE(t1.t_vad_eou_ns <= t1.t_stt_done_ns);
    EXPECT_TRUE(t1.t_stt_done_ns <= t1.t_llm_first_tok_ns);
    EXPECT_TRUE(t1.t_tts_first_chunk_ns <= t1.t_tx_audio_played_ns);
    EXPECT_TRUE(engine.tx_available() > 1000);

    // Explicit barge-in flush check (<25 ms)
    const int64_t flush_ns = engine.request_barge_in();
    EXPECT_TRUE(static_cast<double>(flush_ns) / 1e6 < 25.0);
    EXPECT_TRUE(engine.tx_available() == 0);

    // Turn 2: Caller says DNC ("मेरा नंबर हटा दो") -> Guardrail 1 fires cleanly BEFORE LLM!
    push_speech_and_silence();
    ubvy_turn_telemetry_t t2{};
    bool got_t2 = false;
    for (int wait = 0; wait < 200; ++wait) {
        if (engine.poll_telemetry(t2)) {
            got_t2 = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(got_t2);
    EXPECT_TRUE(t2.dnc_interlock_fired == 1);
    EXPECT_TRUE(t2.llm_tts_overlap_count == 0);
    EXPECT_TRUE(engine.last_barge_in_overlap_count() == 0);

    // Dynamic [FACTS] switch to demo_support_facts.json (zero recompile)
    EXPECT_TRUE(engine.load_facts_json("../config/demo_support_facts.json"));
    EXPECT_TRUE(engine.guardrails().pre_tts.fact_pack().pack_id == "openvoice_support_demo");

    engine.stop();

    std::ifstream tfs(tel_path);
    EXPECT_TRUE(tfs.is_open());
    std::string line;
    int line_count = 0;
    while (std::getline(tfs, line)) {
        if (!line.empty()) ++line_count;
    }
    EXPECT_TRUE(line_count >= 2);
}

void test_stt_loop_and_tag_guard() {
    EXPECT_TRUE(ubvy::sanitize_stt_transcript("हमें <unintelligible> हमें हमें हमें") == "हमें");
    EXPECT_TRUE(ubvy::sanitize_stt_transcript("[noise] कोई बात नहीं कोई बात नहीं कोई बात नहीं <laughter>") == "कोई बात नहीं");
    EXPECT_TRUE(ubvy::sanitize_stt_transcript("बोलो सर बोलो सर बोलो सर") == "बोलो सर");
    const std::string keep_two = ubvy::sanitize_stt_transcript("दो दो");
    EXPECT_TRUE(keep_two == "दो दो");
    EXPECT_TRUE(ubvy::normalize_itn(keep_two) == "2 2");
}

void test_native_cactus_cact_inference() {
    std::string cact_path;
    for (const char* cand : {
             "../artifacts/stt-v3/shruti_telephony_v3.cact",
             "../artifacts/stt_dry_run_v3/export/shruti_telephony_v3.cact",
             "../artifacts/stt-v1/shruti_telephony_v1.cact",
             "../artifacts/stt_dry_run/export/shruti_telephony_v1.cact",
         }) {
        std::ifstream cf_probe(cand, std::ios::binary);
        if (cf_probe.good()) {
            cact_path = cand;
            break;
        }
    }
    const std::string wav_path = "../artifacts/stt_aug_dry_run/sample_00.wav";
    std::ifstream wf(wav_path, std::ios::binary);
    if (cact_path.empty() || !wf.good()) {
        std::cout << "  (skipped native .cact inference: dry-run artifact absent)\n";
        return;
    }
    ubvy::CactusNeedleSttAdapter stt;
    ubvy::SttConfig cfg;
    cfg.model_path = cact_path;
    cfg.sample_rate_hz = 16000;
    cfg.keywords = {"ApnaKirana", "999", "demo"};
    EXPECT_TRUE(stt.load(cfg));
    wf.seekg(44);
    std::vector<int16_t> pcm(32000, 0);
    wf.read(reinterpret_cast<char*>(pcm.data()), static_cast<std::streamsize>(pcm.size() * sizeof(int16_t)));
    const size_t got = static_cast<size_t>(wf.gcount()) / sizeof(int16_t);
    EXPECT_TRUE(got > 1600);
    const auto res = stt.transcribe(pcm.data(), got, 16000);
    EXPECT_TRUE(res.ok);
    std::cout << "  C++ Cactus raw=[" << res.raw_text << "] itn=[" << res.itn_text << "]\n";
}

void test_matcha_frontend_and_ort_tts_options() {
    ubvy::MatchaTextFrontend fe;
    fe.load_vocab_json("../config/matcha_vocab.json");
    fe.load_lexicon_json("../config/hinglish_lexicon.json");

    // Verify Hindi flap consonants ड़/ढ़ preserved while loanword nukta फ़/ज़ normalized
    const std::string badhiya = fe.normalize("बहुत बढ़िया, मैं WhatsApp पर reminder भेज दूँगी।");
    EXPECT_TRUE(badhiya.find("\xE0\xA4\xA2\xE0\xA4\xBC") != std::string::npos);  // ढ + ़ preserved
    EXPECT_TRUE(badhiya.find("वॉट्सऐप") != std::string::npos);
    EXPECT_TRUE(badhiya.find("रिमाइंडर") != std::string::npos);
    for (unsigned char c : badhiya) {
        EXPECT_TRUE(!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')));
    }

    const std::string thodi = fe.normalize("माफ़ कीजिए, थोड़ी ज़हमत हुई।");
    EXPECT_TRUE(thodi.find("\xE0\xA4\xA1\xE0\xA4\xBC") != std::string::npos);  // ड + ़ preserved
    EXPECT_TRUE(thodi.find("माफ") != std::string::npos);

    EXPECT_TRUE(ubvy::tone_name_to_id("neutral") == 0);
    EXPECT_TRUE(ubvy::tone_name_to_id("brisk") == 1);
    EXPECT_TRUE(ubvy::tone_name_to_id("warm") == 2);
    EXPECT_TRUE(ubvy::tone_name_to_id("empathetic") == 3);
    EXPECT_TRUE(ubvy::tone_name_to_id("apologetic") == 4);

    // Verify ORT adapter enforces DisableCpuMemArena, DisableMemPattern, sequential execution
    ubvy::MatchaVocosOrtAdapter stub_tts;
    ubvy::TtsConfig stub_cfg;
    EXPECT_TRUE(stub_tts.load(stub_cfg));
    EXPECT_TRUE(stub_tts.mem_arena_disabled());
    EXPECT_TRUE(stub_tts.mem_pattern_disabled());
    EXPECT_TRUE(stub_tts.ort_sequential_enabled());

    std::ifstream mq("../artifacts/tts-hifigan-16k/matcha_12m_best_n6_qdq.onnx", std::ios::binary);
    std::ifstream hq("../artifacts/tts-hifigan-16k/hifigan_16k_qdq.onnx", std::ios::binary);
    if (mq.good() && hq.good()) {
        ubvy::TtsConfig real_cfg;
        real_cfg.matcha_onnx_path = "../artifacts/tts-hifigan-16k/matcha_12m_best_n6_qdq.onnx";
        real_cfg.vocos_onnx_path = "../artifacts/tts-hifigan-16k/hifigan_16k_qdq.onnx";
        real_cfg.vocab_json_path = "../scripts/matcha_vocab.json";
        real_cfg.lexicon_json_path = "../scripts/hinglish_lexicon.json";
        if (stub_tts.load(real_cfg) && stub_tts.ort_active()) {
            // Long >96-frame sentence exercises chunked 96-frame + 8-frame OLA crossfade path
            const auto ck = stub_tts.synthesize_clause(
                "बहुत बढ़िया, मैं आपको आज शाम 4 बजे WhatsApp पर पूरा demo link और callback reminder भेज रही हूँ।", "warm");
            EXPECT_TRUE(ck.ok);
            EXPECT_TRUE(ck.pcm.size() > 24576);
            std::cout << "  C++ ORT QDQ Matcha+HiFiGAN chunked TTS ok: samples=" << ck.pcm.size() << "\n";
        }
    }
}

class StreamingMockSttEngine final : public ubvy::ISttEngine {
public:
    bool load(const ubvy::SttConfig& cfg) override {
        cfg_ = cfg;
        loaded_ = true;
        return true;
    }
    void set_keywords(const std::vector<std::string>& keywords) override { cfg_.keywords = keywords; }
    ubvy::SttResult transcribe(const int16_t*, size_t, int) override {
        ++transcribe_calls;
        ubvy::SttResult r;
        r.ok = true;
        r.raw_text = "ji haan price bataiye";
        r.itn_text = r.raw_text;
        return r;
    }
    bool supports_streaming() const noexcept override { return true; }
    bool feed_stream_chunk(const int16_t*,
                           size_t,
                           int,
                           std::string& out_committed,
                           std::string& out_pending) override {
        ++stream_chunks;
        committed_ = (stream_chunks >= 2) ? "ji haan price" : "ji haan";
        out_committed = committed_;
        out_pending = "bataiye";
        return true;
    }
    ubvy::SttResult finish_stream() override {
        ++finish_calls;
        ubvy::SttResult r;
        r.ok = true;
        r.raw_text = "ji haan price bataiye";
        r.itn_text = r.raw_text;
        return r;
    }
    void reset_stream() override {
        ++reset_calls;
        committed_.clear();
    }
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "streaming_mock_stt"; }

    int stream_chunks = 0;
    int finish_calls = 0;
    int transcribe_calls = 0;
    int reset_calls = 0;

private:
    ubvy::SttConfig cfg_;
    bool loaded_ = false;
    std::string committed_;
};

class TrackingMockLlmEngine final : public ubvy::ILlmEngine {
public:
    bool load(const ubvy::LlmConfig&, const ubvy::GuardrailsBundle&) override {
        loaded_ = true;
        return true;
    }
    bool snapshot_facts_prefix(const std::string& hdr) override {
        facts_hdr_ = hdr;
        return true;
    }
    bool begin_speculative_prefill(const std::string& partial_caller_text) override {
        ++spec_calls;
        last_spec_text_ = partial_caller_text;
        return true;
    }
    bool rollback_speculative_prefill() override {
        ++rollback_calls;
        last_spec_text_.clear();
        return true;
    }
    ubvy::LlmResponse generate(const std::string&, const std::atomic<bool>* = nullptr) override {
        ubvy::LlmResponse r;
        r.ok = true;
        r.t_first_token_ns = ubvy::monotonic_now_ns();
        r.full_text = "[TONE: warm] [ACTION: CONTINUE] बहुत बढ़िया सर, मैं अभी जानकारी भेज रही हूँ।";
        ubvy::parse_llm_completion(r.full_text, r.tone, r.action, r.spoken_reply, r.clauses);
        r.t_first_clause_ns = ubvy::monotonic_now_ns();
        r.t_done_ns = r.t_first_clause_ns;
        return r;
    }
    bool is_loaded() const noexcept override { return loaded_; }
    const char* backend_name() const noexcept override { return "tracking_mock_llm"; }

    int spec_calls = 0;
    int rollback_calls = 0;
    std::string last_spec_text_;

private:
    bool loaded_ = false;
    std::string facts_hdr_;
};

void test_phonon_resampler_clause1_and_rolling_stt() {
    // 1. Stateful 24 kHz -> 16 kHz resampler across chunk boundaries
    double phase_pos = 0.0;
    float prev_sample = 0.0f;
    bool has_prev = false;
    std::vector<int16_t> out_16k;
    std::vector<float> chunk(4800, 0.0f);
    for (int c = 0; c < 5; ++c) {
        for (size_t i = 0; i < chunk.size(); ++i) {
            const size_t idx = static_cast<size_t>(c) * chunk.size() + i;
            chunk[i] = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(idx) / 24000.0f);
        }
        std::vector<int16_t> out_c;
        ubvy::PhononTtsAdapter::resample_24k_to_16k_chunk(
            chunk.data(), chunk.size(), phase_pos, prev_sample, has_prev, out_c);
        out_16k.insert(out_16k.end(), out_c.begin(), out_c.end());
    }
    EXPECT_TRUE(out_16k.size() >= 15998 && out_16k.size() <= 16002);
    int16_t peak = 0;
    for (int16_t s : out_16k) peak = std::max<int16_t>(peak, static_cast<int16_t>(std::abs(s)));
    EXPECT_TRUE(peak > 14000 && peak < 18000);

    // 2. Clause 1 3-5 word punctuation splitting (comma + em-dash)
    {
        std::string tone, action, spoken;
        std::vector<std::string> clauses;
        ubvy::parse_llm_completion(
            "[TONE: warm] बहुत बढ़िया सर, हम आपको आज शाम चार बजे डेमो भेज रहे हैं। [ACTION: CONTINUE]",
            tone, action, spoken, clauses);
        EXPECT_TRUE(tone == "warm");
        EXPECT_TRUE(action == "CONTINUE");
        EXPECT_TRUE(clauses.size() == 2);
        EXPECT_TRUE(clauses[0] == "बहुत बढ़िया सर,");
    }
    {
        std::string tone, action, spoken;
        std::vector<std::string> clauses;
        ubvy::parse_llm_completion(
            "[TONE: brisk] जी बिल्कुल सर — मैं अभी WhatsApp लिंक भेज रहा हूँ। [ACTION: SEND_WA]",
            tone, action, spoken, clauses);
        EXPECT_TRUE(tone == "brisk");
        EXPECT_TRUE(action == "SEND_WA");
        EXPECT_TRUE(clauses.size() == 2);
        EXPECT_TRUE(clauses[0].find("\xE2\x80\x94") != std::string::npos);
    }

    // 3. Overlapped rolling STT + early-silence speculative prefill inside UbvyRuntimeEngine
    ubvy_runtime_config_t cfg{};
    cfg.guardrails_json_path = "../config/runtime_guardrails.json";
    cfg.facts_json_path = "../config/demo_shop_facts.json";
    cfg.gbnf_path = "../config/telecaller.gbnf";
    cfg.sample_rate_hz = 16000;
    cfg.max_threads_ai = 2;
    cfg.use_mock_engines = 0;

    auto stt = std::make_unique<StreamingMockSttEngine>();
    auto* stt_ptr = stt.get();
    auto llm = std::make_unique<TrackingMockLlmEngine>();
    auto* llm_ptr = llm.get();
    auto tts = std::make_unique<ubvy::MockTtsEngine>();

    ubvy::UbvyRuntimeEngine engine(cfg, std::move(stt), std::move(llm), std::move(tts));
    EXPECT_TRUE(engine.initialize());
    EXPECT_TRUE(engine.start());

    std::vector<int16_t> frame(160, 0);
    // 1.3 s voiced audio pushed at real-time 10 ms ticks triggers >= 480 ms rolling chunks
    for (int f = 0; f < 130; ++f) {
        for (size_t i = 0; i < 160; ++i) {
            const size_t n = static_cast<size_t>(f) * 160 + i;
            frame[i] = static_cast<int16_t>(9000.0 * std::sin(2.0 * 3.14159265 * 220.0 * static_cast<double>(n) / 16000.0));
        }
        engine.push_rx_pcm(frame.data(), 160);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    // 1.5 s silence triggers early speculative decode at ~150 ms and EOU even under hold_turn_ms
    std::fill(frame.begin(), frame.end(), 0);
    ubvy_turn_telemetry_t tel{};
    bool got_tel = false;
    for (int f = 0; f < 150; ++f) {
        engine.push_rx_pcm(frame.data(), 160);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (engine.poll_telemetry(tel) && tel.t_tx_audio_played_ns > 0) {
            got_tel = true;
            break;
        }
    }
    for (int w = 0; w < 50 && !got_tel; ++w) {
        if (engine.poll_telemetry(tel) && tel.t_tx_audio_played_ns > 0) {
            got_tel = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!got_tel) {
        std::cerr << "DEBUG rolling_stt: chunks=" << stt_ptr->stream_chunks
                  << " finish=" << stt_ptr->finish_calls
                  << " transcribe=" << stt_ptr->transcribe_calls
                  << " spec=" << llm_ptr->spec_calls
                  << " tx_avail=" << engine.tx_available()
                  << " tel_eou=" << tel.t_vad_eou_ns
                  << " tel_stt=" << tel.t_stt_done_ns
                  << " tel_tx=" << tel.t_tx_audio_played_ns << "\n";
    }
    EXPECT_TRUE(got_tel);
    EXPECT_TRUE(stt_ptr->stream_chunks >= 1);
    EXPECT_TRUE(stt_ptr->finish_calls >= 1);
    EXPECT_TRUE(llm_ptr->spec_calls >= 1);
    EXPECT_TRUE(engine.tx_available() > 0);
    engine.stop();
}

void test_half_duplex_echo_gate_and_min_speech() {
    // 1. Mobile VAD RMS gate rejects low-level room noise (amp=300 -> RMS ~0.0065 < 0.02)
    ubvy::SileroVadV6 mobile_vad;
    mobile_vad.configure(0.65f, 0.02f);
    std::vector<int16_t> low_noise(512, 0);
    for (size_t i = 0; i < low_noise.size(); ++i) {
        low_noise[i] = static_cast<int16_t>(300.0 * std::sin(6.283185307179586 * 180.0 * static_cast<double>(i) / 16000.0));
    }
    for (int k = 0; k < 10; ++k) {
        EXPECT_TRUE(!mobile_vad.process_frame_512(low_noise.data()).is_speech);
    }

    // 2. Half-duplex speakerphone gates mic echo during SPEAKING & COOLDOWN + enforces min_speech_ms=320
    ubvy_runtime_config_t cfg{};
    cfg.guardrails_json_path = "../config/runtime_guardrails.json";
    cfg.facts_json_path = "../config/demo_shop_facts.json";
    cfg.gbnf_path = "../config/telecaller.gbnf";
    cfg.sample_rate_hz = 16000;
    cfg.max_threads_ai = 1;
    cfg.use_mock_engines = 1;
    cfg.vad_threshold = 0.65f;
    cfg.vad_min_rms = 0.02f;
    cfg.min_speech_ms = 320;
    cfg.eou_silence_ms = 550;
    cfg.post_playback_cooldown_ms = 120;
    cfg.half_duplex_speakerphone = 1;
    cfg.allow_voice_barge_in = 0;
    cfg.disable_speculative_rolling_stt = 1;

    auto stt = std::make_unique<ubvy::MockSttEngine>();
    auto llm = std::make_unique<ubvy::MockLlmEngine>();
    auto tts = std::make_unique<ubvy::MockTtsEngine>();
    stt->set_scripted_transcripts({"तुम्हारा नाम क्या है"});
    llm->set_scripted_responses({"[TONE: warm] मेरा नाम नेहा है। [ACTION: CONTINUE]"});

    ubvy::UbvyRuntimeEngine engine(cfg, std::move(stt), std::move(llm), std::move(tts));
    EXPECT_TRUE(engine.initialize());
    EXPECT_TRUE(engine.start());

    std::vector<int16_t> sp_short(512 * 4, 0);  // 128 ms (< 320 ms min_speech_ms)
    for (size_t i = 0; i < sp_short.size(); ++i) {
        sp_short[i] = static_cast<int16_t>(9000.0 * std::sin(6.283185307179586 * 160.0 * static_cast<double>(i) / 16000.0));
    }
    std::vector<int16_t> sil_600(512 * 19, 0);  // ~608 ms silence (> 550 ms eou)
    engine.push_rx_pcm(sp_short.data(), sp_short.size());
    engine.push_rx_pcm(sil_600.data(), sil_600.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ubvy_turn_telemetry_t t_skip{};
    EXPECT_TRUE(!engine.poll_telemetry(t_skip));  // <320 ms burst ignored!

    // Valid >= 320 ms utterance triggers turn
    std::vector<int16_t> sp_ok(512 * 12, 0);  // 384 ms (>= 320 ms)
    for (size_t i = 0; i < sp_ok.size(); ++i) {
        sp_ok[i] = static_cast<int16_t>(10000.0 * std::sin(6.283185307179586 * 160.0 * static_cast<double>(i) / 16000.0));
    }
    engine.push_rx_pcm(sp_ok.data(), sp_ok.size());
    engine.push_rx_pcm(sil_600.data(), sil_600.size());

    bool saw_tx = false;
    for (int w = 0; w < 150; ++w) {
        if (engine.tx_available() > 0) {
            saw_tx = true;
            // While TX audio is pending (SPEAKING), speaker echo pushed to RX must be gated/dropped!
            EXPECT_TRUE(engine.push_rx_pcm(sp_ok.data(), 512) == 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(saw_tx);

    // Tap-to-Interrupt flushes TX immediately and resumes listening cleanly
    const int64_t flush_ns = engine.interrupt_turn();
    EXPECT_TRUE(static_cast<double>(flush_ns) / 1e6 < 25.0);
    EXPECT_TRUE(engine.tx_available() == 0);
    engine.stop();
}

}  // namespace

int main() {
    RUN_TEST(test_spsc_rings_and_bargein_flush);
    RUN_TEST(test_clause_stitcher_and_slope);
    RUN_TEST(test_guardrails_all_four_real_files);
    RUN_TEST(test_hindi_itn_and_speed);
    RUN_TEST(test_dual_ipa_g2p_and_prefix_schwa);
    RUN_TEST(test_vad_yin_wada_and_hinglish_endpointer);
    RUN_TEST(test_end_to_end_two_core_loopback_and_telemetry);
    RUN_TEST(test_stt_loop_and_tag_guard);
    RUN_TEST(test_native_cactus_cact_inference);
    RUN_TEST(test_matcha_frontend_and_ort_tts_options);
    RUN_TEST(test_phonon_resampler_clause1_and_rolling_stt);
    RUN_TEST(test_half_duplex_echo_gate_and_min_speech);
    std::cout << "ALL " << g_tests_passed << " NATIVE RUNTIME TESTS PASSED\n";
    return 0;
}
