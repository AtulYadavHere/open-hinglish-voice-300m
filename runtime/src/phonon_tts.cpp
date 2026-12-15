#include "ubvy/engines.hpp"
#include "ubvy/telemetry.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace ubvy {

namespace {

constexpr uint32_t kPttsUnitCpu = 0;

struct PttsResult {
    uint32_t frames;
    size_t samples;
    double ttfa_ms;
    double total_ms;
};

using PttsFrameFn = bool (*)(const float* pcm, size_t n, void* user);

struct PttsFfiApi {
    void* (*ptts_new)(const char* dir, uint32_t unit, const char* lang) = nullptr;
    bool (*ptts_speak)(void* h, const char* text, PttsFrameFn cb, void* user, PttsResult* out) = nullptr;
    const char* (*ptts_voices)(const void* h) = nullptr;
    bool (*ptts_set_voice)(void* h, const char* name) = nullptr;
    bool (*ptts_add_voice)(void* h, const char* name, const char* path) = nullptr;
    bool (*ptts_set_language)(void* h, const char* lang) = nullptr;
    bool (*ptts_set_temperature)(void* h, float temperature) = nullptr;
    void (*ptts_set_seed)(void* h, uint64_t seed) = nullptr;
    const char* (*ptts_last_error)(const void* h) = nullptr;
    void (*ptts_free)(void* h) = nullptr;
};

bool file_exists(const std::string& p) {
    if (p.empty()) return false;
    struct stat st {};
    return ::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool dir_has_phonon_checkpoint(const std::string& dir) {
    return file_exists(dir + "/config.json") &&
           (file_exists(dir + "/model.q8.gguf") || file_exists(dir + "/model.q4k.gguf") ||
            file_exists(dir + "/model.safetensors"));
}

std::string resolve_existing_file(const std::vector<std::string>& candidates) {
    for (const auto& c : candidates) {
        if (file_exists(c)) return c;
    }
    return "";
}

std::string replace_danda_utf8(std::string text) {
    size_t pos = 0;
    while ((pos = text.find("\xE0\xA5\xA4", pos)) != std::string::npos) {
        text.replace(pos, 3, ".");
        pos += 1;
    }
    pos = 0;
    while ((pos = text.find("\xE0\xA5\xA5", pos)) != std::string::npos) {
        text.replace(pos, 3, ".");
        pos += 1;
    }
    return text;
}

struct StreamCallbackCtx {
    ITtsEngine::PcmChunkCallback on_pcm;
    std::vector<int16_t> full_pcm;
    double phase_pos = 0.0;
    float prev_sample = 0.0f;
    bool has_prev = false;
    int64_t t_first_chunk_ns = 0;
    std::atomic<bool> aborted{false};
};

bool ptts_frame_callback(const float* pcm, size_t n, void* user) {
    auto* ctx = static_cast<StreamCallbackCtx*>(user);
    if (!ctx || !pcm || n == 0) return true;
    std::vector<int16_t> chunk_16k;
    PhononTtsAdapter::resample_24k_to_16k_chunk(
        pcm, n, ctx->phase_pos, ctx->prev_sample, ctx->has_prev, chunk_16k);
    if (!chunk_16k.empty()) {
        if (ctx->t_first_chunk_ns == 0) {
            ctx->t_first_chunk_ns = monotonic_now_ns();
        }
        ctx->full_pcm.insert(ctx->full_pcm.end(), chunk_16k.begin(), chunk_16k.end());
        if (ctx->on_pcm && !ctx->on_pcm(chunk_16k.data(), chunk_16k.size())) {
            ctx->aborted.store(true, std::memory_order_release);
            return false;
        }
    }
    return true;
}

std::atomic<uint64_t> g_tmp_seq{0};

}  // namespace

void PhononTtsAdapter::resample_24k_to_16k_chunk(const float* pcm_24k,
                                                 size_t n_24k,
                                                 double& phase_pos,
                                                 float& prev_sample,
                                                 bool& has_prev,
                                                 std::vector<int16_t>& out_16k) {
    out_16k.clear();
    if (!pcm_24k || n_24k == 0) return;

    // 24 kHz -> 16 kHz step ratio is 1.5 input samples per output sample.
    constexpr double kRatio = 1.5;
    out_16k.reserve(static_cast<size_t>(static_cast<double>(n_24k) / kRatio) + 2);

    while (phase_pos < static_cast<double>(n_24k) - 1.0) {
        double y = 0.0;
        if (phase_pos < 0.0) {
            const double frac = phase_pos + 1.0;
            const double s0 = has_prev ? static_cast<double>(prev_sample) : static_cast<double>(pcm_24k[0]);
            const double s1 = static_cast<double>(pcm_24k[0]);
            y = s0 * (1.0 - frac) + s1 * frac;
        } else {
            const size_t idx0 = static_cast<size_t>(phase_pos);
            const size_t idx1 = (idx0 + 1 < n_24k) ? (idx0 + 1) : idx0;
            const double frac = phase_pos - static_cast<double>(idx0);
            y = static_cast<double>(pcm_24k[idx0]) * (1.0 - frac) + static_cast<double>(pcm_24k[idx1]) * frac;
        }
        const double clamped = std::max(-0.99, std::min(0.99, y));
        out_16k.push_back(static_cast<int16_t>(std::lrint(clamped * 32767.0)));
        phase_pos += kRatio;
    }

    prev_sample = pcm_24k[n_24k - 1];
    has_prev = true;
    phase_pos -= static_cast<double>(n_24k);
}

PhononTtsAdapter::~PhononTtsAdapter() {
    if (ptts_handle_ && ffi_api_) {
        auto* api = static_cast<PttsFfiApi*>(ffi_api_);
        if (api->ptts_free) api->ptts_free(ptts_handle_);
    }
    ptts_handle_ = nullptr;
    delete static_cast<PttsFfiApi*>(ffi_api_);
    ffi_api_ = nullptr;
    if (ffi_dl_) {
        ::dlclose(ffi_dl_);
        ffi_dl_ = nullptr;
    }
}

bool PhononTtsAdapter::load(const TtsConfig& cfg) {
    cfg_ = cfg;
    loaded_ = false;
    using_ffi_ = false;

    if (!cfg_.vocab_json_path.empty()) frontend_.load_vocab_json(cfg_.vocab_json_path);
    if (!cfg_.lexicon_json_path.empty()) frontend_.load_lexicon_json(cfg_.lexicon_json_path);

    const std::string threads_str = std::to_string(std::max(1, cfg_.rayon_num_threads));
    // Pin Rayon, OMP, and target quant BEFORE first ptts_new or standalone ptts invocation.
    ::setenv("RAYON_NUM_THREADS", threads_str.c_str(), 1);
    ::setenv("OMP_NUM_THREADS", threads_str.c_str(), 1);
    if (cfg_.phonon_quant == "q4k" || cfg_.phonon_quant == "q8" || cfg_.phonon_quant == "q8_0") {
        ::setenv("PTTS_QUANT", cfg_.phonon_quant.c_str(), 1);
    }

    if (!dir_has_phonon_checkpoint(cfg_.phonon_model_dir)) {
        return false;
    }

    if (cfg_.phonon_quant == "q4k" && file_exists(cfg_.phonon_model_dir + "/model.q4k.gguf")) {
        weights_name_ = "model.q4k.gguf";
    } else if ((cfg_.phonon_quant == "q8" || cfg_.phonon_quant == "q8_0") &&
               file_exists(cfg_.phonon_model_dir + "/model.q8.gguf")) {
        weights_name_ = "model.q8.gguf";
    } else if (file_exists(cfg_.phonon_model_dir + "/model.q4k.gguf")) {
        weights_name_ = "model.q4k.gguf";
    } else if (file_exists(cfg_.phonon_model_dir + "/model.q8.gguf")) {
        weights_name_ = "model.q8.gguf";
    } else {
        weights_name_ = "model.safetensors";
    }

    // 1. Primary path: native C FFI shared library (`libptts_ffi.so`).
#ifdef __ANDROID__
    const std::string ffi_path = !cfg_.ptts_ffi_lib_path.empty() ? cfg_.ptts_ffi_lib_path : "libptts_ffi.so";
#else
    const std::string ffi_path = resolve_existing_file({
        cfg_.ptts_ffi_lib_path,
        "./build/libptts_ffi.so",
        "./libptts_ffi.so",
        "/usr/local/lib/libptts_ffi.so",
    });
#endif
    if (!ffi_path.empty()) {
        void* dl = ::dlopen(ffi_path.c_str(), RTLD_LAZY);
        if (dl) {
            auto* api = new PttsFfiApi();
            api->ptts_new = reinterpret_cast<void* (*)(const char*, uint32_t, const char*)>(::dlsym(dl, "ptts_new"));
            api->ptts_speak = reinterpret_cast<bool (*)(void*, const char*, PttsFrameFn, void*, PttsResult*)>(
                ::dlsym(dl, "ptts_speak"));
            api->ptts_voices = reinterpret_cast<const char* (*)(const void*)>(::dlsym(dl, "ptts_voices"));
            api->ptts_set_voice = reinterpret_cast<bool (*)(void*, const char*)>(::dlsym(dl, "ptts_set_voice"));
            api->ptts_add_voice = reinterpret_cast<bool (*)(void*, const char*, const char*)>(
                ::dlsym(dl, "ptts_add_voice"));
            api->ptts_set_language = reinterpret_cast<bool (*)(void*, const char*)>(::dlsym(dl, "ptts_set_language"));
            api->ptts_set_temperature = reinterpret_cast<bool (*)(void*, float)>(::dlsym(dl, "ptts_set_temperature"));
            api->ptts_set_seed = reinterpret_cast<void (*)(void*, uint64_t)>(::dlsym(dl, "ptts_set_seed"));
            api->ptts_last_error = reinterpret_cast<const char* (*)(const void*)>(::dlsym(dl, "ptts_last_error"));
            api->ptts_free = reinterpret_cast<void (*)(void*)>(::dlsym(dl, "ptts_free"));

            if (api->ptts_new && api->ptts_speak && api->ptts_free) {
                void* h = api->ptts_new(cfg_.phonon_model_dir.c_str(), kPttsUnitCpu, "hi");
                if (h) {
                    if (api->ptts_set_temperature) {
                        api->ptts_set_temperature(h, cfg_.phonon_temperature);
                    }
                    if (api->ptts_set_seed) {
                        api->ptts_set_seed(h, cfg_.phonon_seed);
                    }
                    ffi_dl_ = dl;
                    ffi_api_ = api;
                    ptts_handle_ = h;
                    using_ffi_ = true;
                    loaded_ = true;
                    backend_label_ = "phonon_40m_hi_ptts_ffi";
                    if (!cfg_.phonon_voice.empty() && cfg_.phonon_voice != "default" &&
                        cfg_.phonon_voice != "default-voice") {
                        set_voice(cfg_.phonon_voice);
                    }
                    return true;
                }
            }
            delete api;
            ::dlclose(dl);
        }
    }

#ifdef __ANDROID__
    // Android runs exclusively in-process via libptts_ffi.so (no CLI subprocess fallback).
    return false;
#else
    // 2. Standalone CLI pipe/tmpfs bridge fallback if libptts_ffi.so could not be built on host.
    cli_bin_path_ = resolve_existing_file({
        cfg_.ptts_cli_bin_path,
        "./ptts",
        "/usr/local/bin/ptts",
    });
    if (!cli_bin_path_.empty()) {
        loaded_ = true;
        using_ffi_ = false;
        backend_label_ = "phonon_40m_hi_ptts_bridge";
        return true;
    }

    return false;
#endif
}

bool PhononTtsAdapter::set_voice(const std::string& voice_name) {
    cfg_.phonon_voice = voice_name;
    if (!loaded_ || !using_ffi_ || !ptts_handle_ || !ffi_api_) {
        return loaded_;
    }
    auto* api = static_cast<PttsFfiApi*>(ffi_api_);
    if (voice_name.empty() || voice_name == "default" || voice_name == "default-voice") {
        if (api->ptts_set_voice && api->ptts_set_voice(ptts_handle_, "default")) {
            return true;
        }
        const std::string def_path = cfg_.phonon_model_dir + "/default-voice.safetensors";
        if (file_exists(def_path) && api->ptts_add_voice &&
            api->ptts_add_voice(ptts_handle_, "default", def_path.c_str())) {
            return api->ptts_set_voice ? api->ptts_set_voice(ptts_handle_, "default") : true;
        }
        return true;
    }
    if (api->ptts_set_voice && api->ptts_set_voice(ptts_handle_, voice_name.c_str())) {
        return true;
    }
    const std::string vp = cfg_.phonon_model_dir + "/voices/" + voice_name + ".safetensors";
    if (file_exists(vp) && api->ptts_add_voice &&
        api->ptts_add_voice(ptts_handle_, voice_name.c_str(), vp.c_str())) {
        return api->ptts_set_voice ? api->ptts_set_voice(ptts_handle_, voice_name.c_str()) : true;
    }
    return false;
}

TtsAudioChunk PhononTtsAdapter::synthesize_clause(const std::string& text_utf8, const std::string& tone_name) {
    return synthesize_clause_stream(text_utf8, tone_name, PcmChunkCallback{});
}

TtsAudioChunk PhononTtsAdapter::synthesize_clause_stream(const std::string& text_utf8,
                                                        const std::string& tone_name,
                                                        const PcmChunkCallback& on_pcm) {
    (void)tone_name;
    TtsAudioChunk res{};
    if (!loaded_ || text_utf8.empty()) {
        res.error = "phonon_tts_not_loaded_or_empty_text";
        return res;
    }

    std::string norm_text = replace_danda_utf8(frontend_.normalize(text_utf8));
    if (norm_text.empty()) norm_text = replace_danda_utf8(text_utf8);

    if (using_ffi_ && ptts_handle_ && ffi_api_) {
        auto* api = static_cast<PttsFfiApi*>(ffi_api_);
        StreamCallbackCtx ctx;
        ctx.on_pcm = on_pcm;
        PttsResult pres{};
        const bool ok = api->ptts_speak(ptts_handle_, norm_text.c_str(), &ptts_frame_callback, &ctx, &pres);
        res.t_first_chunk_ns = ctx.t_first_chunk_ns > 0 ? ctx.t_first_chunk_ns : monotonic_now_ns();
        res.t_matcha_done_ns = res.t_first_chunk_ns;
        res.t_vocoder_all_done_ns = monotonic_now_ns();
        if (!ok && !ctx.aborted.load(std::memory_order_acquire)) {
            res.error = api->ptts_last_error ? api->ptts_last_error(ptts_handle_) : "ptts_speak_failed";
            return res;
        }
        res.pcm = std::move(ctx.full_pcm);
        res.ok = !res.pcm.empty();
        return res;
    }

#ifdef __ANDROID__
    res.error = "phonon_ffi_unavailable";
    return res;
#else
    if (cli_bin_path_.empty()) {
        res.error = "phonon_backend_unavailable";
        return res;
    }

    // Standalone CLI bridge via tmpfs WAV (/dev/shm avoids disk latency) + immediate chunk stream.
    const uint64_t seq = g_tmp_seq.fetch_add(1, std::memory_order_relaxed);
    std::string tmp_wav = "/dev/shm/ubvy_ptts_" + std::to_string(::getpid()) + "_" + std::to_string(seq) + ".wav";
    struct stat shm_st {};
    if (::stat("/dev/shm", &shm_st) != 0) {
        tmp_wav = "/tmp/ubvy_ptts_" + std::to_string(::getpid()) + "_" + std::to_string(seq) + ".wav";
    }

    const std::string threads_str = std::to_string(std::max(1, cfg_.rayon_num_threads));
    const std::string temp_str = std::to_string(cfg_.phonon_temperature);
    const std::string seed_str = std::to_string(cfg_.phonon_seed);
    const std::string quant_flag = (weights_name_ == "model.q4k.gguf") ? "q4k" : "q8_0";

    std::vector<const char*> argv;
    argv.push_back(cli_bin_path_.c_str());
    argv.push_back("-m");
    argv.push_back(cfg_.phonon_model_dir.c_str());
    argv.push_back("--weights");
    argv.push_back(weights_name_.c_str());
    argv.push_back("--quant");
    argv.push_back(quant_flag.c_str());
    argv.push_back("--lang");
    argv.push_back("hi");
    argv.push_back("--threads");
    argv.push_back(threads_str.c_str());
    argv.push_back("-t");
    argv.push_back(temp_str.c_str());
    argv.push_back("-s");
    argv.push_back(seed_str.c_str());
    if (!cfg_.phonon_voice.empty()) {
        argv.push_back("-v");
        argv.push_back(cfg_.phonon_voice.c_str());
    }
    argv.push_back("-o");
    argv.push_back(tmp_wav.c_str());
    argv.push_back(norm_text.c_str());
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        res.error = "fork_failed_for_ptts";
        return res;
    }
    if (pid == 0) {
        const int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        ::execv(cli_bin_path_.c_str(), const_cast<char* const*>(argv.data()));
        ::_exit(127);
    }

    int status = 0;
    ::waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        ::unlink(tmp_wav.c_str());
        res.error = "ptts_cli_nonzero_exit";
        return res;
    }

    std::ifstream wf(tmp_wav, std::ios::binary | std::ios::ate);
    const std::streamoff fsz = wf.good() ? static_cast<std::streamoff>(wf.tellg()) : std::streamoff(0);
    if (fsz <= 44) {
        ::unlink(tmp_wav.c_str());
        res.error = "ptts_cli_empty_wav";
        return res;
    }
    const size_t n24 = static_cast<size_t>((fsz - 44) / 2);
    std::vector<int16_t> pcm24_i16(n24);
    wf.seekg(44, std::ios::beg);
    wf.read(reinterpret_cast<char*>(pcm24_i16.data()), static_cast<std::streamsize>(n24 * sizeof(int16_t)));
    wf.close();
    ::unlink(tmp_wav.c_str());

    std::vector<float> pcm24_f32(n24);
    for (size_t i = 0; i < n24; ++i) {
        pcm24_f32[i] = static_cast<float>(pcm24_i16[i]) / 32768.0f;
    }

    // Stream resampled 16 kHz PCM out immediately in 80 ms chunks to match streaming contract.
    double phase_pos = 0.0;
    float prev_s = 0.0f;
    bool has_prev = false;
    constexpr size_t k24kChunk = 1920;  // 80 ms @ 24 kHz
    std::vector<int16_t> chunk_16k;
    for (size_t off = 0; off < n24; off += k24kChunk) {
        const size_t take = std::min(k24kChunk, n24 - off);
        resample_24k_to_16k_chunk(pcm24_f32.data() + off, take, phase_pos, prev_s, has_prev, chunk_16k);
        if (!chunk_16k.empty()) {
            if (res.t_first_chunk_ns == 0) res.t_first_chunk_ns = monotonic_now_ns();
            res.pcm.insert(res.pcm.end(), chunk_16k.begin(), chunk_16k.end());
            if (on_pcm && !on_pcm(chunk_16k.data(), chunk_16k.size())) {
                break;
            }
        }
    }
    res.t_matcha_done_ns = res.t_first_chunk_ns > 0 ? res.t_first_chunk_ns : monotonic_now_ns();
    res.t_vocoder_all_done_ns = monotonic_now_ns();
    res.ok = !res.pcm.empty();
    return res;
#endif
}

}  // namespace ubvy
