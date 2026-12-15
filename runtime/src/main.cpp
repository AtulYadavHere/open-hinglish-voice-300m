#include <iostream>
#include <string>

#include "ubvy/ubvy_c_api.h"

int main(int argc, char** argv) {
    std::string guardrails_path = "../config/runtime_guardrails.json";
    std::string facts_path = "../config/demo_shop_facts.json";
    std::string gbnf_path = "../config/telecaller.gbnf";
    std::string telemetry_path = "";
    std::string phonon_dir = "../models/phonon-40m-hi";
    std::string phonon_voice = "";
    bool mock_mode = true;
    bool legacy_matcha = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--version") {
            std::cout << ubvy_version() << "\n";
            return 0;
        } else if (arg == "--guardrails" && i + 1 < argc) {
            guardrails_path = argv[++i];
        } else if (arg == "--facts" && i + 1 < argc) {
            facts_path = argv[++i];
        } else if (arg == "--gbnf" && i + 1 < argc) {
            gbnf_path = argv[++i];
        } else if (arg == "--telemetry" && i + 1 < argc) {
            telemetry_path = argv[++i];
        } else if (arg == "--phonon-dir" && i + 1 < argc) {
            phonon_dir = argv[++i];
        } else if (arg == "--voice" && i + 1 < argc) {
            phonon_voice = argv[++i];
        } else if (arg == "--native") {
            mock_mode = false;
        } else if (arg == "--legacy-matcha-tts") {
            legacy_matcha = true;
        }
    }

    ubvy_runtime_config_t cfg{};
    cfg.guardrails_json_path = guardrails_path.c_str();
    cfg.facts_json_path = facts_path.c_str();
    cfg.gbnf_path = gbnf_path.c_str();
    cfg.telemetry_jsonl_path = telemetry_path.empty() ? nullptr : telemetry_path.c_str();
    cfg.sample_rate_hz = 16000;
    cfg.max_threads_ai = 2;
    cfg.enable_ngram_simple = 0;
    cfg.use_mock_engines = mock_mode ? 1 : 0;
    cfg.phonon_model_dir = phonon_dir.c_str();
    cfg.phonon_voice = phonon_voice.empty() ? nullptr : phonon_voice.c_str();
    cfg.use_legacy_matcha_tts = legacy_matcha ? 1 : 0;

    ubvy_engine_t* eng = ubvy_engine_create(&cfg);
    if (!eng) {
        std::cerr << "Failed to initialize ubvy_voice_daemon\n";
        return 1;
    }
    std::cout << ubvy_version() << " initialized (facts=" << facts_path << ")\n";
    ubvy_engine_destroy(eng);
    return 0;
}
