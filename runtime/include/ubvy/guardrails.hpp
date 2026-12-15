#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ubvy {

// Lightweight zero-dependency JSON AST for guardrails & facts/*.json.
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::vector<std::pair<std::string, JsonValue>> obj_val;

    const JsonValue* find(const std::string& key) const noexcept;
    std::string as_string(const std::string& fallback = "") const;
    double as_number(double fallback = 0.0) const noexcept;
};

bool parse_json(const std::string& src, JsonValue& out, std::string& err);
bool read_file_to_string(const std::string& path, std::string& out);

// Guardrail 1: Compiled flat-state Aho-Corasick DNC / TRAI interlock (<5 us).
class AhoCorasickDNC {
public:
    struct MatchResult {
        bool triggered = false;
        std::string matched_rule;
        double latency_us = 0.0;
    };

    void clear();
    void build(const std::vector<std::string>& phrases);
    bool load_from_guardrails_json(const JsonValue& root);
    MatchResult detect(const std::string& caller_text_utf8) const;
    size_t pattern_count() const noexcept { return patterns_.size(); }

private:
    struct State {
        int32_t next[256];
        int32_t fail = 0;
        int32_t out_pattern = -1;
        State() {
            for (int i = 0; i < 256; ++i) next[i] = -1;
        }
    };
    struct PatternMeta {
        std::string text;
        bool ascii_boundary_only = false;
    };

    std::vector<State> states_;
    std::vector<PatternMeta> patterns_;

    static std::string normalize_utf8_ascii_lower(const std::string& s);
    static bool is_ascii_alnum(unsigned char c) noexcept;
};

// Guardrail 2: Logit-bias table loaded from runtime_guardrails.json (105 Roman-Hindi IDs).
struct LogitBiasEntry {
    int32_t token_id = 0;
    float bias = -1e9f;
};

class RomanHindiBiasTable {
public:
    bool load_from_guardrails_json(const JsonValue& root);
    const std::vector<int32_t>& blocked_ids() const noexcept { return blocked_ids_; }
    const std::unordered_set<std::string>& blocked_words() const noexcept { return blocked_words_; }
    std::vector<LogitBiasEntry> build_llama_biases(float neg_inf_bias = -1e9f) const;
    const std::unordered_map<std::string, int32_t>& tag_to_id() const noexcept { return tag_to_id_; }
    size_t blocked_count() const noexcept { return blocked_ids_.size(); }

    // Completed-word buffer check to catch multi-subword splits (e.g. "par"+"so" -> "parso").
    bool would_form_blocked_word(const std::string& pending_ascii_word, const std::string& next_piece) const;
    static void advance_ascii_word(std::string& pending_ascii_word, const std::string& accepted_piece);

private:
    std::vector<int32_t> blocked_ids_;
    std::unordered_set<std::string> blocked_words_;
    std::unordered_map<std::string, int32_t> tag_to_id_;
};

// Guardrail 3: telecaller.gbnf loader + p_drop probability distortion checker.
class GbnfDistortionGuard {
public:
    struct DropEval {
        float p_drop = 0.0f;
        bool trigger_fallback = false;
        std::string fallback_reply;
    };

    bool load_gbnf_file(const std::string& path);
    const std::string& raw_grammar() const noexcept { return raw_grammar_; }
    std::string build_dynamic_grammar(const std::vector<std::string>& allowed_numbers) const;
    DropEval evaluate_p_drop(const std::vector<float>& logits,
                             const std::vector<uint8_t>& allowed_mask,
                             float max_p_drop = 0.40f) const;

private:
    std::string raw_grammar_;
    std::vector<std::string> allowed_tones_;
    std::vector<std::string> allowed_actions_;
};

// Fact pack parsed from facts/*.json.
struct FactPackData {
    std::string pack_id;
    std::string business_name;
    std::string vertical;
    std::string callback_window = "10:00-19:00 IST";
    std::vector<std::pair<std::string, std::string>> slots;
    std::vector<std::string> approved_claims;
    std::vector<std::string> forbidden_claims;
    std::vector<std::string> forbidden_keywords;
    std::unordered_set<std::string> allowed_numbers;
};

bool load_fact_pack_json(const std::string& json_text, FactPackData& out, std::string& err);
bool load_fact_pack_file(const std::string& path, FactPackData& out, std::string& err);

// Guardrail 4: Pre-TTS deterministic [FACTS] numeric + TRAI 10:00-19:00 IST verifier (<50 us).
class PreTtsFactsVerifier {
public:
    struct VerifyResult {
        bool passed = true;
        std::string reason;
        std::vector<std::string> unsourced_numbers;
        std::vector<std::string> invalid_clock_times;
        std::vector<std::string> matched_forbidden_claims;
        double latency_us = 0.0;
    };

    void set_fact_pack(const FactPackData& pack);
    const FactPackData& fact_pack() const noexcept { return pack_; }

    VerifyResult verify(const std::string& candidate_reply_utf8,
                        const std::vector<std::string>& caller_history_utf8,
                        const std::string& action_tag = "") const;

    static void extract_numbers_normalized(const std::string& text_utf8,
                                           std::vector<std::string>& out_numbers);

private:
    FactPackData pack_;
};

// Combined bundle of all 4 runtime guardrails.
struct GuardrailsBundle {
    AhoCorasickDNC dnc;
    RomanHindiBiasTable roman_bias;
    GbnfDistortionGuard gbnf;
    PreTtsFactsVerifier pre_tts;

    bool load_all(const std::string& guardrails_json_path,
                  const std::string& gbnf_path,
                  const std::string& facts_json_path,
                  std::string& err);
};

}  // namespace ubvy
