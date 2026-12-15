#include <iostream>
#include <string>
#include <vector>

#include "ubvy/engines.hpp"
#include "ubvy/guardrails.hpp"

int main(int argc, char** argv) {
    std::string gguf_path;
    std::string guardrails_path = "../config/runtime_guardrails.json";
    std::string gbnf_path = "../config/telecaller.gbnf";
    std::string facts_path = "../config/demo_shop_facts.json";
    std::string sys_prompt =
        "मेरा नाम नेहा है और मैं एक मददगार हिंदी वॉइस असिस्टेंट हूँ। हमेशा सीधे, सरल और छोटे वाक्यों में जवाब दो।";
    bool multi_turn = true;
    int threads = 2;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--single-turn") {
            multi_turn = false;
        } else if (i + 1 < argc) {
            if (arg == "--gguf") gguf_path = argv[++i];
            else if (arg == "--guardrails") guardrails_path = argv[++i];
            else if (arg == "--gbnf") gbnf_path = argv[++i];
            else if (arg == "--facts") facts_path = argv[++i];
            else if (arg == "--system") sys_prompt = argv[++i];
            else if (arg == "--threads") threads = std::stoi(argv[++i]);
        }
    }

    if (gguf_path.empty()) {
        std::cerr << "Usage: eval_5q_hinglish --gguf <path_to_model.gguf> [--single-turn] [--threads 2]\n";
        return 1;
    }

    ubvy::GuardrailsBundle g;
    std::string err;
    if (!g.load_all(guardrails_path, gbnf_path, facts_path, err)) {
        std::cerr << "Failed to load configs: " << err << "\n";
        return 2;
    }

    ubvy::LlamaCppLlmAdapter llm;
    ubvy::LlmConfig cfg;
    cfg.gguf_path = gguf_path;
    cfg.n_ctx = 1024;
    cfg.n_threads = threads;
    cfg.kv_cache_q8_0 = true;
    if (!llm.load(cfg, g)) {
        std::cerr << "Failed to load GGUF: " << gguf_path << "\n";
        return 3;
    }

    std::cout << "Model: " << gguf_path << "\n";
    std::cout << "Mode:  " << (llm.is_telecaller_model() ? "telecaller_gbnf" : "general_chat_template")
              << " | multi_turn=" << (multi_turn ? "true" : "false") << "\n\n";

    const std::vector<std::string> questions = {
        "तुम्हारा नाम क्या है?",
        "सिर्फ अपना नाम बताओ",
        "तुम क्या काम करती हो?",
        "नमस्ते, कैसे हो?",
        "मुझे दो मिनट का डेमो देखना है"
    };

    std::vector<ubvy::ChatTurn> history;
    for (size_t i = 0; i < questions.size(); ++i) {
        ubvy::LlmResponse r;
        if (llm.is_telecaller_model()) {
            const std::string p = sys_prompt + " [STAGE: " + (i == 0 ? "OPEN" : "PITCH") +
                                  "] [CALLER|EMOTION=neutral] " + questions[i];
            r = llm.generate(p);
        } else {
            r = llm.generate_chat(sys_prompt, history, questions[i]);
        }
        std::cout << "Q" << (i + 1) << ": " << questions[i] << "\n"
                  << "OUT: " << r.spoken_reply << "\n"
                  << "METRICS: tok/s=" << r.decode_tok_per_s << " | ttft_ms=" << r.ttft_ms
                  << " | ok=" << (r.ok ? "true" : "false") << "\n\n";
        if (multi_turn && r.ok) {
            history.push_back({questions[i], r.spoken_reply});
            if (history.size() > 3) history.erase(history.begin());
        }
    }
    return 0;
}
