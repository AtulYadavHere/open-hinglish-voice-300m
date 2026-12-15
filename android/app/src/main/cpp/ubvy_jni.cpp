#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "ubvy/daemon.hpp"
#include "ubvy/engines.hpp"
#include "ubvy/ubvy_c_api.h"

namespace {

constexpr const char* kLogTag = "UbvyVoiceJni";

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kLogTag, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, kLogTag, __VA_ARGS__)

std::mutex g_engine_mu;
std::unique_ptr<ubvy::UbvyRuntimeEngine> g_engine;
std::string g_last_error;
std::string g_models_dir;

bool is_regular_file(const std::string& p) {
    struct stat st {};
    return !p.empty() && ::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool is_directory(const std::string& p) {
    struct stat st {};
    return !p.empty() && ::stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string find_first_with_ext(const std::string& dir, const std::string& ext) {
    if (!is_directory(dir)) return "";
    DIR* d = ::opendir(dir.c_str());
    if (!d) return "";
    std::string found;
    while (struct dirent* ent = ::readdir(d)) {
        const std::string name = ent->d_name;
        if (name.size() > ext.size() &&
            name.compare(name.size() - ext.size(), ext.size(), ext) == 0) {
            const std::string full = dir + "/" + name;
            if (is_regular_file(full)) {
                found = full;
                break;
            }
        }
    }
    ::closedir(d);
    return found;
}

std::string resolve_first_file(const std::vector<std::string>& candidates) {
    for (const auto& p : candidates) {
        if (is_regular_file(p)) return p;
    }
    return "";
}

double read_vm_rss_mb() {
    std::FILE* fp = std::fopen("/proc/self/status", "r");
    if (!fp) return 0.0;
    char line[256];
    double rss_mb = 0.0;
    while (std::fgets(line, sizeof(line), fp)) {
        long kb = 0;
        if (std::sscanf(line, "VmRSS:%ld kB", &kb) == 1) {
            rss_mb = static_cast<double>(kb) / 1024.0;
            break;
        }
    }
    std::fclose(fp);
    return rss_mb;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) out += ' ';
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string jstring_to_std(JNIEnv* env, jstring js) {
    if (!js) return "";
    const char* utf = env->GetStringUTFChars(js, nullptr);
    if (!utf) return "";
    std::string res(utf);
    env->ReleaseStringUTFChars(js, utf);
    return res;
}

}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_ubvy_voice_UbvyNative_nativeInit(
    JNIEnv* env,
    jobject /*thiz*/,
    jstring jModelsDir,
    jstring jQuant,
    jstring jVoiceName,
    jint jThreads) {
    const std::string models_dir = jstring_to_std(env, jModelsDir);
    const std::string quant = jstring_to_std(env, jQuant);
    const std::string voice_name = jstring_to_std(env, jVoiceName);
    const int threads = std::clamp(static_cast<int>(jThreads), 1, 4);

    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (g_engine) {
        g_engine->stop();
        g_engine.reset();
    }
    g_last_error.clear();
    g_models_dir = models_dir;

    if (models_dir.empty() || !is_directory(models_dir)) {
        g_last_error = "Models directory missing: " + models_dir;
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }

    ::setenv("CACTUS_TELEMETRY", "0", 1);
    ::setenv("DO_NOT_TRACK", "1", 1);
    const std::string thr_s = std::to_string(threads);
    ::setenv("RAYON_NUM_THREADS", thr_s.c_str(), 1);
    ::setenv("OMP_NUM_THREADS", thr_s.c_str(), 1);
    const std::string norm_quant = (quant == "q8" || quant == "q8_0") ? "q8_0" : "q4k";
    ::setenv("PTTS_QUANT", norm_quant.c_str(), 1);

    std::string stt_cact = resolve_first_file({
        models_dir + "/shruti/shruti_telephony_v1.cact",
        models_dir + "/shruti/shruti.cact",
    });
    if (stt_cact.empty()) stt_cact = find_first_with_ext(models_dir + "/shruti", ".cact");
    if (stt_cact.empty()) {
        g_last_error = "Missing Shruti .cact in " + models_dir + "/shruti/";
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }

    std::string llm_gguf = find_first_with_ext(models_dir + "/gemma", ".gguf");
    if (!llm_gguf.empty() && llm_gguf.find("ubvy_voice_116m_mixed.gguf") != std::string::npos) {
        // Prefer any user-imported general GGUF in gemma/ if present alongside the base 116M file.
        DIR* d = ::opendir((models_dir + "/gemma").c_str());
        if (d) {
            while (struct dirent* ent = ::readdir(d)) {
                const std::string name = ent->d_name;
                if (name.size() > 5 && name.compare(name.size() - 5, 5, ".gguf") == 0 &&
                    name != "ubvy_voice_116m_mixed.gguf") {
                    const std::string cand = models_dir + "/gemma/" + name;
                    if (is_regular_file(cand)) {
                        llm_gguf = cand;
                        break;
                    }
                }
            }
            ::closedir(d);
        }
    }
    if (llm_gguf.empty()) {
        g_last_error = "Missing Gemma .gguf in " + models_dir + "/gemma/";
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }

    const std::string phonon_dir = models_dir + "/phonon-40m-hi";
    if (!is_regular_file(phonon_dir + "/config.json") || !is_regular_file(phonon_dir + "/tokenizer.json")) {
        g_last_error = "Missing config.json or tokenizer.json in " + phonon_dir;
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }
    const std::string wanted_gguf = phonon_dir + (norm_quant == "q8_0" ? "/model.q8.gguf" : "/model.q4k.gguf");
    if (!is_regular_file(wanted_gguf) &&
        !is_regular_file(phonon_dir + "/model.q4k.gguf") &&
        !is_regular_file(phonon_dir + "/model.q8.gguf")) {
        g_last_error = "Missing model.q4k.gguf / model.q8.gguf in " + phonon_dir;
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }

    const std::string parent_dir = [&]() {
        const size_t slash = models_dir.find_last_of('/');
        return (slash == std::string::npos) ? models_dir : models_dir.substr(0, slash);
    }();

    const std::string guardrails_json = resolve_first_file({
        models_dir + "/gemma/runtime_guardrails.json",
        models_dir + "/config/runtime_guardrails.json",
        parent_dir + "/config/runtime_guardrails.json",
    });
    const std::string gbnf_path = resolve_first_file({
        models_dir + "/gemma/telecaller.gbnf",
        models_dir + "/config/telecaller.gbnf",
        parent_dir + "/config/telecaller.gbnf",
    });
    const std::string facts_path = resolve_first_file({
        models_dir + "/gemma/facts.json",
        models_dir + "/config/facts.json",
        parent_dir + "/config/facts.json",
    });

    if (guardrails_json.empty() || gbnf_path.empty() || facts_path.empty()) {
        g_last_error = "Missing guardrails/gbnf/facts config under " + models_dir + " or " + parent_dir + "/config";
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }

    ubvy_runtime_config_t cfg{};
    cfg.sample_rate_hz = 16000;
    cfg.max_threads_ai = static_cast<uint32_t>(threads);
    cfg.guardrails_json_path = guardrails_json.c_str();
    cfg.facts_json_path = facts_path.c_str();
    cfg.gbnf_path = gbnf_path.c_str();
    cfg.llm_gguf_path = llm_gguf.c_str();
    cfg.stt_cact_path = stt_cact.c_str();
    cfg.phonon_model_dir = phonon_dir.c_str();
    cfg.phonon_voice = voice_name.empty() ? "default" : voice_name.c_str();
    cfg.phonon_quant = norm_quant.c_str();
    cfg.ptts_ffi_lib_path = "libptts_ffi.so";
    cfg.use_legacy_matcha_tts = 0;
    cfg.use_mock_engines = 0;
    cfg.enable_ngram_simple = 0;
    cfg.vad_threshold = 0.65f;
    cfg.vad_min_rms = 0.02f;
    cfg.min_speech_ms = 320;
    cfg.eou_silence_ms = 550;
    cfg.post_playback_cooldown_ms = 450;
    cfg.half_duplex_speakerphone = 1;
    cfg.allow_voice_barge_in = 0;
    cfg.disable_speculative_rolling_stt = 1;

    LOGI("nativeInit: stt=%s llm=%s phonon=%s quant=%s threads=%d",
         stt_cact.c_str(), llm_gguf.c_str(), phonon_dir.c_str(), norm_quant.c_str(), threads);
    auto engine = std::make_unique<ubvy::UbvyRuntimeEngine>(cfg);
    if (!engine->initialize()) {
        g_last_error = "UbvyRuntimeEngine::initialize() failed (check Shruti/Gemma/Phonon weights & libptts_ffi.so)";
        LOGE("%s", g_last_error.c_str());
        return JNI_FALSE;
    }

    g_engine = std::move(engine);
    LOGI("Initialized native engine: stt=%s llm=%s phonon=%s (%s voice=%s) RSS=%.1f MB",
         stt_cact.c_str(), llm_gguf.c_str(), phonon_dir.c_str(), norm_quant.c_str(),
         voice_name.c_str(), read_vm_rss_mb());
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_ubvy_voice_UbvyNative_nativeStartSession(
    JNIEnv* env,
    jobject /*thiz*/,
    jstring jSystemPrompt) {
    const std::string sys_prompt = jstring_to_std(env, jSystemPrompt);
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (!g_engine) {
        g_last_error = "Engine not initialized";
        return JNI_FALSE;
    }
    g_engine->set_system_prompt(sys_prompt);
    return g_engine->start() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_ubvy_voice_UbvyNative_nativePushMicPcm(
    JNIEnv* env,
    jobject /*thiz*/,
    jshortArray jPcm16k,
    jint jCount) {
    if (!jPcm16k || jCount <= 0) return;
    std::unique_lock<std::mutex> lk(g_engine_mu, std::try_to_lock);
    if (!lk.owns_lock() || !g_engine) return;
    const jsize n = std::min(jCount, env->GetArrayLength(jPcm16k));
    if (n <= 0) return;

    std::array<int16_t, 2048> stack_buf{};
    if (n <= static_cast<jsize>(stack_buf.size())) {
        env->GetShortArrayRegion(jPcm16k, 0, n, stack_buf.data());
        g_engine->push_rx_pcm(stack_buf.data(), static_cast<size_t>(n));
    } else {
        std::vector<int16_t> dyn_buf(static_cast<size_t>(n));
        env->GetShortArrayRegion(jPcm16k, 0, n, dyn_buf.data());
        g_engine->push_rx_pcm(dyn_buf.data(), dyn_buf.size());
    }
}

JNIEXPORT jint JNICALL
Java_com_ubvy_voice_UbvyNative_nativePullSpeakerPcm(
    JNIEnv* env,
    jobject /*thiz*/,
    jshortArray jOutPcm16k,
    jint jMaxCount) {
    if (!jOutPcm16k || jMaxCount <= 0) return 0;
    std::unique_lock<std::mutex> lk(g_engine_mu, std::try_to_lock);
    if (!lk.owns_lock() || !g_engine) return 0;
    const jsize cap = std::min(jMaxCount, env->GetArrayLength(jOutPcm16k));
    if (cap <= 0) return 0;

    std::array<int16_t, 2048> stack_buf{};
    if (cap <= static_cast<jsize>(stack_buf.size())) {
        const size_t got = g_engine->pop_tx_pcm(stack_buf.data(), static_cast<size_t>(cap));
        if (got > 0) {
            env->SetShortArrayRegion(jOutPcm16k, 0, static_cast<jsize>(got), stack_buf.data());
        }
        return static_cast<jint>(got);
    }
    std::vector<int16_t> dyn_buf(static_cast<size_t>(cap));
    const size_t got = g_engine->pop_tx_pcm(dyn_buf.data(), dyn_buf.size());
    if (got > 0) {
        env->SetShortArrayRegion(jOutPcm16k, 0, static_cast<jsize>(got), dyn_buf.data());
    }
    return static_cast<jint>(got);
}

JNIEXPORT jboolean JNICALL
Java_com_ubvy_voice_UbvyNative_nativeSetVoice(
    JNIEnv* env,
    jobject /*thiz*/,
    jstring jVoiceName) {
    const std::string voice_name = jstring_to_std(env, jVoiceName);
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (!g_engine || !g_engine->tts_engine()) return JNI_FALSE;
    auto* phonon = dynamic_cast<ubvy::PhononTtsAdapter*>(g_engine->tts_engine());
    if (!phonon) return JNI_FALSE;
    return phonon->set_voice(voice_name) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_ubvy_voice_UbvyNative_nativeGetTelemetryJson(
    JNIEnv* env,
    jobject /*thiz*/) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    const double rss_mb = read_vm_rss_mb();

    double stt_ms = 0.0;
    double llm_ms = 0.0;
    double tts_ttfa_ms = 0.0;
    std::string last_user;
    std::string last_ai;
    std::string state = "idle";
    uint64_t turn_id = 0;
    bool telecaller_model = true;

    if (g_engine) {
        const auto snap = g_engine->ui_snapshot();
        state = snap.state;
        last_user = snap.last_user_text;
        last_ai = snap.last_ai_text;
        turn_id = g_engine->current_turn_id();
        telecaller_model = g_engine->is_telecaller_llm();
        if (snap.has_telemetry && snap.telemetry.t_vad_eou_ns > 0) {
            const auto& t = snap.telemetry;
            if (t.t_stt_done_ns > t.t_vad_eou_ns) {
                stt_ms = static_cast<double>(t.t_stt_done_ns - t.t_vad_eou_ns) / 1e6;
            }
            if (t.t_llm_first_tok_ns > t.t_stt_done_ns && t.t_stt_done_ns > 0) {
                llm_ms = static_cast<double>(t.t_llm_first_tok_ns - t.t_stt_done_ns) / 1e6;
            }
            if (t.t_tx_audio_played_ns > t.t_llm_first_tok_ns && t.t_llm_first_tok_ns > 0) {
                tts_ttfa_ms = static_cast<double>(t.t_tx_audio_played_ns - t.t_llm_first_tok_ns) / 1e6;
            } else if (t.t_tts_first_chunk_ns > t.t_vad_eou_ns) {
                tts_ttfa_ms = static_cast<double>(t.t_tts_first_chunk_ns - t.t_vad_eou_ns) / 1e6;
            }
        }
    }

    std::ostringstream oss;
    oss << "{"
        << "\"stt_ms\":" << stt_ms << ","
        << "\"llm_first_tok_ms\":" << llm_ms << ","
        << "\"tts_ttfa_ms\":" << tts_ttfa_ms << ","
        << "\"vm_rss_mb\":" << rss_mb << ","
        << "\"last_user_text\":\"" << json_escape(last_user) << "\","
        << "\"last_ai_text\":\"" << json_escape(last_ai) << "\","
        << "\"state\":\"" << json_escape(state) << "\","
        << "\"turn_id\":" << turn_id << ","
        << "\"telecaller_model\":" << (telecaller_model ? "true" : "false") << ","
        << "\"error\":\"" << json_escape(g_last_error) << "\""
        << "}";
    return env->NewStringUTF(oss.str().c_str());
}

JNIEXPORT void JNICALL
Java_com_ubvy_voice_UbvyNative_nativeInterrupt(
    JNIEnv* /*env*/,
    jobject /*thiz*/) {
    std::unique_lock<std::mutex> lk(g_engine_mu, std::try_to_lock);
    if (lk.owns_lock() && g_engine) {
        g_engine->interrupt_turn();
    }
}

JNIEXPORT void JNICALL
Java_com_ubvy_voice_UbvyNative_nativeRequestBargeIn(
    JNIEnv* /*env*/,
    jobject /*thiz*/) {
    std::unique_lock<std::mutex> lk(g_engine_mu, std::try_to_lock);
    if (lk.owns_lock() && g_engine) {
        g_engine->interrupt_turn();
    }
}

JNIEXPORT void JNICALL
Java_com_ubvy_voice_UbvyNative_nativeSetAudioPolicy(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean jHalfDuplexSpeakerphone,
    jboolean jAllowVoiceBargeIn) {
    std::unique_lock<std::mutex> lk(g_engine_mu, std::try_to_lock);
    if (lk.owns_lock() && g_engine) {
        g_engine->set_audio_policy(jHalfDuplexSpeakerphone == JNI_TRUE, jAllowVoiceBargeIn == JNI_TRUE);
    }
}

JNIEXPORT void JNICALL
Java_com_ubvy_voice_UbvyNative_nativeSetSpeakerHwActive(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean jPlaying) {
    std::unique_lock<std::mutex> lk(g_engine_mu, std::try_to_lock);
    if (lk.owns_lock() && g_engine) {
        g_engine->set_speaker_hw_active(jPlaying == JNI_TRUE);
    }
}

JNIEXPORT void JNICALL
Java_com_ubvy_voice_UbvyNative_nativeShutdown(
    JNIEnv* /*env*/,
    jobject /*thiz*/) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (g_engine) {
        g_engine->stop();
        g_engine.reset();
    }
    LOGI("Native engine shut down cleanly");
}

}  // extern "C"
