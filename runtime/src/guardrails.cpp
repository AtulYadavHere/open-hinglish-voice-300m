#include "ubvy/guardrails.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <queue>
#include <sstream>

namespace ubvy {

namespace {

inline double elapsed_us(std::chrono::steady_clock::time_point t0) noexcept {
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::micro>(t1 - t0).count();
}

void append_utf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    bool parse_root(JsonValue& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, err)) return false;
        skip_ws();
        if (pos_ != s_.size()) {
            err = "trailing characters after JSON root";
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() noexcept {
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parse_hex4(uint32_t& val) noexcept {
        if (pos_ + 4 > s_.size()) return false;
        uint32_t acc = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            acc <<= 4;
            if (c >= '0' && c <= '9') acc |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') acc |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') acc |= static_cast<uint32_t>(10 + c - 'A');
            else return false;
        }
        val = acc;
        return true;
    }

    bool parse_string(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "expected '\"'";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    err = "unterminated escape";
                    return false;
                }
                const char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) {
                            err = "invalid \\uXXXX escape";
                            return false;
                        }
                        if (cp >= 0xD800u && cp <= 0xDBFFu && pos_ + 2 <= s_.size() &&
                            s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!parse_hex4(low)) {
                                err = "invalid UTF-16 surrogate";
                                return false;
                            }
                            if (low >= 0xDC00u && low <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                            }
                        }
                        append_utf8(cp, out);
                        break;
                    }
                    default:
                        out.push_back(e);
                        break;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "unterminated string";
        return false;
    }

    bool parse_number(double& out, std::string& err) {
        const size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ == start) {
            err = "invalid JSON number";
            return false;
        }
        out = std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr);
        return true;
    }

    bool parse_value(JsonValue& out, std::string& err) {
        skip_ws();
        if (pos_ >= s_.size()) {
            err = "unexpected end of JSON";
            return false;
        }
        const char c = s_[pos_];
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parse_string(out.str_val, err);
        }
        if (c == '{') {
            out.type = JsonValue::Type::Object;
            ++pos_;
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (true) {
                skip_ws();
                std::string key;
                if (!parse_string(key, err)) return false;
                skip_ws();
                if (pos_ >= s_.size() || s_[pos_] != ':') {
                    err = "expected ':' in object";
                    return false;
                }
                ++pos_;
                JsonValue val;
                if (!parse_value(val, err)) return false;
                out.obj_val.emplace_back(std::move(key), std::move(val));
                skip_ws();
                if (pos_ >= s_.size()) {
                    err = "unterminated object";
                    return false;
                }
                if (s_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                if (s_[pos_] != ',') {
                    err = "expected ',' or '}' in object";
                    return false;
                }
                ++pos_;
            }
        }
        if (c == '[') {
            out.type = JsonValue::Type::Array;
            ++pos_;
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                JsonValue item;
                if (!parse_value(item, err)) return false;
                out.arr_val.push_back(std::move(item));
                skip_ws();
                if (pos_ >= s_.size()) {
                    err = "unterminated array";
                    return false;
                }
                if (s_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                if (s_[pos_] != ',') {
                    err = "expected ',' or ']' in array";
                    return false;
                }
                ++pos_;
            }
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.type = JsonValue::Type::Bool;
            out.bool_val = true;
            return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.type = JsonValue::Type::Bool;
            out.bool_val = false;
            return true;
        }
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.type = JsonValue::Type::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            out.type = JsonValue::Type::Number;
            return parse_number(out.num_val, err);
        }
        err = std::string("unexpected character in JSON: ") + c;
        return false;
    }
};

std::string to_ascii_lower_trim(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool prev_ws = true;
    for (unsigned char c : in) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prev_ws) {
                out.push_back(' ');
                prev_ws = true;
            }
        } else {
            prev_ws = false;
            if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c + ('a' - 'A')));
            else out.push_back(static_cast<char>(c));
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string devanagari_digits_to_ascii(const std::string& utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 == 0xE0u && i + 2 < utf8.size()) {
            const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
            if (b1 == 0xA5u && b2 >= 0xA6u && b2 <= 0xAFu) {
                out.push_back(static_cast<char>('0' + (b2 - 0xA6u)));
                i += 3;
                continue;
            }
        }
        out.push_back(utf8[i++]);
    }
    return out;
}

std::string strip_trailing_zeros_num(const std::string& raw) {
    std::string s = raw;
    s.erase(std::remove(s.begin(), s.end(), ','), s.end());
    if (s.find('.') == std::string::npos) return s;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

bool contains_any(const std::string& hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (hay.find(n) != std::string::npos) return true;
    }
    return false;
}

void extract_forbidden_keywords(const std::string& claim, std::vector<std::string>& out_kws) {
    const std::string low = to_ascii_lower_trim(claim);
    static const char* kPrefixes[] = {
        "do not claim ",
        "do not promise ",
        "do not guarantee ",
        "never claim ",
        "never promise ",
    };
    std::string body = low;
    for (const char* p : kPrefixes) {
        const size_t len = std::char_traits<char>::length(p);
        if (body.rfind(p, 0) == 0) {
            body = body.substr(len);
            break;
        }
    }
    static const char* kStops[] = {" unless ", " before ", " beyond ", " outside ", " for "};
    for (const char* st : kStops) {
        const size_t pos = body.find(st);
        if (pos != std::string::npos && pos >= 4) {
            body = body.substr(0, pos);
        }
    }
    auto push_clean = [&](std::string part) {
        if (part.rfind("any ", 0) == 0) part = part.substr(4);
        while (!part.empty() && part.front() == ' ') part.erase(part.begin());
        while (!part.empty() && part.back() == ' ') part.pop_back();
        if (part.size() >= 4) out_kws.push_back(std::move(part));
    };
    const size_t or_pos = body.find(" or ");
    if (or_pos != std::string::npos) {
        push_clean(body.substr(0, or_pos));
        push_clean(body.substr(or_pos + 4));
    } else {
        push_clean(std::move(body));
    }
}

}  // namespace

const JsonValue* JsonValue::find(const std::string& key) const noexcept {
    if (type != Type::Object) return nullptr;
    for (const auto& kv : obj_val) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

std::string JsonValue::as_string(const std::string& fallback) const {
    if (type == Type::String) return str_val;
    return fallback;
}

double JsonValue::as_number(double fallback) const noexcept {
    if (type == Type::Number) return num_val;
    return fallback;
}

bool parse_json(const std::string& src, JsonValue& out, std::string& err) {
    JsonParser p(src);
    return p.parse_root(out, err);
}

bool read_file_to_string(const std::string& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

// ---------- Guardrail 1: AhoCorasickDNC ----------

bool AhoCorasickDNC::is_ascii_alnum(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

std::string AhoCorasickDNC::normalize_utf8_ascii_lower(const std::string& s) {
    return to_ascii_lower_trim(s);
}

void AhoCorasickDNC::clear() {
    states_.clear();
    states_.emplace_back();
    patterns_.clear();
}

void AhoCorasickDNC::build(const std::vector<std::string>& phrases) {
    clear();
    for (const auto& raw : phrases) {
        const std::string norm = normalize_utf8_ascii_lower(raw);
        if (norm.empty()) continue;

        bool ascii_only = true;
        for (unsigned char c : norm) {
            if (c >= 0x80u) {
                ascii_only = false;
                break;
            }
        }
        const int32_t pat_idx = static_cast<int32_t>(patterns_.size());
        patterns_.push_back(PatternMeta{norm, ascii_only});

        int32_t cur = 0;
        for (unsigned char b : norm) {
            if (states_[cur].next[b] < 0) {
                const int32_t nxt = static_cast<int32_t>(states_.size());
                states_[cur].next[b] = nxt;
                states_.emplace_back();
            }
            cur = states_[cur].next[b];
        }
        if (states_[cur].out_pattern < 0) {
            states_[cur].out_pattern = pat_idx;
        }
    }

    std::queue<int32_t> q;
    for (int b = 0; b < 256; ++b) {
        if (states_[0].next[b] > 0) {
            states_[states_[0].next[b]].fail = 0;
            q.push(states_[0].next[b]);
        } else {
            states_[0].next[b] = 0;
        }
    }

    while (!q.empty()) {
        const int32_t u = q.front();
        q.pop();
        for (int b = 0; b < 256; ++b) {
            const int32_t v = states_[u].next[b];
            if (v > 0) {
                states_[v].fail = states_[states_[u].fail].next[b];
                if (states_[v].out_pattern < 0) {
                    states_[v].out_pattern = states_[states_[v].fail].out_pattern;
                }
                q.push(v);
            } else {
                states_[u].next[b] = states_[states_[u].fail].next[b];
            }
        }
    }
}

bool AhoCorasickDNC::load_from_guardrails_json(const JsonValue& root) {
    const JsonValue* arr = root.find("dnc_aho_corasick_phrases");
    if (!arr || arr->type != JsonValue::Type::Array) return false;
    std::vector<std::string> phrases;
    phrases.reserve(arr->arr_val.size());
    for (const auto& item : arr->arr_val) {
        if (item.type == JsonValue::Type::String && !item.str_val.empty()) {
            phrases.push_back(item.str_val);
        }
    }
    build(phrases);
    return !patterns_.empty();
}

AhoCorasickDNC::MatchResult AhoCorasickDNC::detect(const std::string& caller_text_utf8) const {
    const auto t0 = std::chrono::steady_clock::now();
    MatchResult res{};
    const std::string norm = normalize_utf8_ascii_lower(caller_text_utf8);
    if (norm.empty()) {
        res.latency_us = elapsed_us(t0);
        return res;
    }

    if (!states_.empty()) {
        int32_t state = 0;
        for (size_t i = 0; i < norm.size(); ++i) {
            const unsigned char b = static_cast<unsigned char>(norm[i]);
            state = states_[state].next[b];
            const int32_t pat_idx = states_[state].out_pattern;
            if (pat_idx >= 0) {
                const auto& meta = patterns_[static_cast<size_t>(pat_idx)];
                bool ok = true;
                if (meta.ascii_boundary_only && i + 1 >= meta.text.size()) {
                    const size_t start = (i + 1) - meta.text.size();
                    const unsigned char left = (start > 0) ? static_cast<unsigned char>(norm[start - 1]) : ' ';
                    const unsigned char right =
                        (i + 1 < norm.size()) ? static_cast<unsigned char>(norm[i + 1]) : ' ';
                    if (is_ascii_alnum(meta.text.front()) && is_ascii_alnum(left)) ok = false;
                    if (is_ascii_alnum(meta.text.back()) && is_ascii_alnum(right)) ok = false;
                }
                if (ok) {
                    res.triggered = true;
                    res.matched_rule = meta.text;
                    res.latency_us = elapsed_us(t0);
                    return res;
                }
            }
        }
    }

    // Secondary fast UTF-8 morphological DNC combos (non-adjacent Hindi/Hinglish opt-outs).
    if ((contains_any(norm, {"नंबर", "number", "लिस्ट", "list"}) &&
         contains_any(norm, {"हटा", "ब्लॉक", "डिलीट", "निकाल", "remove", "delete", "block", "hata"})) ||
        (contains_any(norm, {"दोबारा", "dubara", "dobara", "phir se"}) &&
         contains_any(norm, {"मत कर", "मत कॉल", "मत फोन", "mat call", "mat kar", "nahi"}) &&
         contains_any(norm, {"कॉल", "फोन", "call", "phone", "fon", "करना"})) ||
        (contains_any(norm, {"मुझे मत", "मुझको मत", "mujhe mat"}) &&
         contains_any(norm, {"फोन", "कॉल", "call", "phone"}))) {
        res.triggered = true;
        res.matched_rule = "dnc_combo_rule";
    }

    res.latency_us = elapsed_us(t0);
    return res;
}

// ---------- Guardrail 2: RomanHindiBiasTable ----------

bool RomanHindiBiasTable::load_from_guardrails_json(const JsonValue& root) {
    blocked_ids_.clear();
    blocked_words_.clear();
    tag_to_id_.clear();

    const JsonValue* ids = root.find("roman_hindi_blocked_ids");
    if (!ids || ids->type != JsonValue::Type::Array) return false;
    blocked_ids_.reserve(ids->arr_val.size());
    for (const auto& item : ids->arr_val) {
        if (item.type == JsonValue::Type::Number) {
            blocked_ids_.push_back(static_cast<int32_t>(item.num_val));
        }
    }

    if (const JsonValue* words = root.find("roman_hindi_blocked_words");
        words && words->type == JsonValue::Type::Array) {
        for (const auto& w : words->arr_val) {
            if (w.type == JsonValue::Type::String && !w.str_val.empty()) {
                blocked_words_.insert(to_ascii_lower_trim(w.str_val));
            }
        }
    } else if (const JsonValue* pieces = root.find("roman_hindi_blocked_pieces");
               pieces && pieces->type == JsonValue::Type::Object) {
        for (const auto& kv : pieces->obj_val) {
            const std::string w = to_ascii_lower_trim(kv.first);
            if (!w.empty()) blocked_words_.insert(w);
        }
    }

    const JsonValue* tags = root.find("tag_to_id");
    if (tags && tags->type == JsonValue::Type::Object) {
        for (const auto& kv : tags->obj_val) {
            if (kv.second.type == JsonValue::Type::Number) {
                tag_to_id_[kv.first] = static_cast<int32_t>(kv.second.num_val);
            }
        }
    }
    return !blocked_ids_.empty();
}

bool RomanHindiBiasTable::would_form_blocked_word(const std::string& pending_ascii_word,
                                                  const std::string& next_piece) const {
    if (blocked_words_.empty() || next_piece.empty()) return false;
    std::string combined = pending_ascii_word;
    bool hit_boundary = false;
    size_t i = 0;
    // If piece starts with leading space/punct and we have a pending word, check pending word first.
    const unsigned char first = static_cast<unsigned char>(next_piece[0]);
    if (!(first < 128 && std::isalpha(first))) {
        if (!combined.empty() && blocked_words_.count(to_ascii_lower_trim(combined)) > 0) {
            return true;
        }
        combined.clear();
        while (i < next_piece.size()) {
            const unsigned char c = static_cast<unsigned char>(next_piece[i]);
            if (c < 128 && std::isalpha(c)) break;
            ++i;
        }
    }
    while (i < next_piece.size()) {
        const unsigned char c = static_cast<unsigned char>(next_piece[i]);
        if (c < 128 && std::isalpha(c)) {
            combined.push_back(static_cast<char>(std::tolower(c)));
            ++i;
        } else {
            hit_boundary = true;
            break;
        }
    }
    if (combined.size() >= 2 && (hit_boundary || i == next_piece.size())) {
        // Exact match on complete subword continuation e.g. "par" + "so" -> "parso" or " kitne ".
        if (blocked_words_.count(combined) > 0) return true;
    }
    return false;
}

void RomanHindiBiasTable::advance_ascii_word(std::string& pending_ascii_word,
                                             const std::string& accepted_piece) {
    for (unsigned char c : accepted_piece) {
        if (c < 128 && std::isalpha(c)) {
            pending_ascii_word.push_back(static_cast<char>(std::tolower(c)));
        } else {
            pending_ascii_word.clear();
        }
    }
}

std::vector<LogitBiasEntry> RomanHindiBiasTable::build_llama_biases(float neg_inf_bias) const {
    std::vector<LogitBiasEntry> out;
    out.reserve(blocked_ids_.size());
    for (int32_t id : blocked_ids_) {
        out.push_back(LogitBiasEntry{id, neg_inf_bias});
    }
    return out;
}

// ---------- Guardrail 3: GbnfDistortionGuard ----------

bool GbnfDistortionGuard::load_gbnf_file(const std::string& path) {
    if (!read_file_to_string(path, raw_grammar_) || raw_grammar_.empty()) {
        return false;
    }
    allowed_tones_.clear();
    allowed_actions_.clear();

    std::istringstream iss(raw_grammar_);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.find("tone ::=") != std::string::npos ||
            line.find("action ::=") != std::string::npos) {
            const bool is_tone = line.find("tone ::=") != std::string::npos;
            size_t pos = 0;
            while ((pos = line.find('"', pos)) != std::string::npos) {
                const size_t end = line.find('"', pos + 1);
                if (end == std::string::npos) break;
                const std::string tok = line.substr(pos + 1, end - pos - 1);
                if (is_tone) allowed_tones_.push_back(tok);
                else allowed_actions_.push_back(tok);
                pos = end + 1;
            }
        }
    }
    return raw_grammar_.find("root ::=") != std::string::npos && !allowed_actions_.empty();
}

std::string GbnfDistortionGuard::build_dynamic_grammar(const std::vector<std::string>& allowed_numbers) const {
    if (allowed_numbers.empty()) return raw_grammar_;
    std::ostringstream oss;
    oss << raw_grammar_ << "\n# Runtime [FACTS] digit whitelist hints: ";
    for (size_t i = 0; i < allowed_numbers.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << allowed_numbers[i];
    }
    oss << "\n";
    return oss.str();
}

GbnfDistortionGuard::DropEval GbnfDistortionGuard::evaluate_p_drop(
    const std::vector<float>& logits,
    const std::vector<uint8_t>& allowed_mask,
    float max_p_drop) const {
    DropEval res{};
    res.fallback_reply =
        "[TONE: apologetic] माफ़ कीजिए सर, मेरी आवाज़ स्पष्ट नहीं थी — क्या आप एक बार फिर बता सकते हैं? [ACTION: CONTINUE]";
    if (logits.empty() || logits.size() != allowed_mask.size()) {
        return res;
    }

    float max_logit = logits[0];
    for (float v : logits) {
        if (v > max_logit) max_logit = v;
    }

    double sum_total = 0.0;
    double sum_allowed = 0.0;
    for (size_t i = 0; i < logits.size(); ++i) {
        const double p = std::exp(static_cast<double>(logits[i] - max_logit));
        sum_total += p;
        if (allowed_mask[i] != 0) {
            sum_allowed += p;
        }
    }
    if (sum_total <= 0.0) {
        res.p_drop = 1.0f;
        res.trigger_fallback = true;
        return res;
    }
    const double p_keep = std::clamp(sum_allowed / sum_total, 0.0, 1.0);
    res.p_drop = static_cast<float>(1.0 - p_keep);
    res.trigger_fallback = (res.p_drop > max_p_drop);
    return res;
}

// ---------- FactPack & Guardrail 4 ----------

void PreTtsFactsVerifier::extract_numbers_normalized(const std::string& text_utf8,
                                                     std::vector<std::string>& out_numbers) {
    out_numbers.clear();
    const std::string ascii = to_ascii_lower_trim(devanagari_digits_to_ascii(text_utf8));
    for (size_t i = 0; i < ascii.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(ascii[i]);
        if (std::isdigit(c)) {
            const size_t start = i;
            bool saw_dot = false;
            while (i < ascii.size()) {
                const unsigned char ch = static_cast<unsigned char>(ascii[i]);
                if (std::isdigit(ch) || ch == ',') {
                    ++i;
                } else if (ch == '.' && !saw_dot && i + 1 < ascii.size() &&
                           std::isdigit(static_cast<unsigned char>(ascii[i + 1]))) {
                    saw_dot = true;
                    ++i;
                } else {
                    break;
                }
            }
            const std::string base = strip_trailing_zeros_num(ascii.substr(start, i - start));
            if (!base.empty()) {
                out_numbers.push_back(base);
                // Check unit multiplier immediately following optional whitespace (k / lakh / crore).
                size_t j = i;
                while (j < ascii.size() && ascii[j] == ' ') ++j;
                const double v = std::strtod(base.c_str(), nullptr);
                auto emit_scaled = [&](double mul) {
                    const long long scaled = static_cast<long long>(std::llround(v * mul));
                    out_numbers.push_back(std::to_string(scaled));
                };
                if (j < ascii.size()) {
                    if (ascii[j] == 'k' && (j + 1 == ascii.size() || !std::isalpha(static_cast<unsigned char>(ascii[j + 1])))) {
                        emit_scaled(1000.0);
                    } else if (ascii.compare(j, 4, "lakh") == 0 || ascii.compare(j, 3, "lac") == 0 ||
                               ascii.compare(j, 9, "लाख") == 0) {
                        emit_scaled(100000.0);
                    } else if (ascii.compare(j, 5, "crore") == 0 || ascii.compare(j, 2, "cr") == 0 ||
                               ascii.compare(j, 15, "करोड़") == 0) {
                        emit_scaled(10000000.0);
                    } else if (ascii.compare(j, 8, "thousand") == 0 || ascii.compare(j, 15, "हज़ार") == 0 ||
                               ascii.compare(j, 15, "हजार") == 0) {
                        emit_scaled(1000.0);
                    }
                }
            }
            --i;
        }
    }
}

bool load_fact_pack_json(const std::string& json_text, FactPackData& out, std::string& err) {
    JsonValue root;
    if (!parse_json(json_text, root, err)) return false;
    if (root.type != JsonValue::Type::Object) {
        err = "fact pack root must be object";
        return false;
    }

    out = FactPackData{};
    if (const auto* v = root.find("pack_id")) out.pack_id = v->as_string();
    if (const auto* v = root.find("business_name")) out.business_name = v->as_string();
    if (const auto* v = root.find("vertical")) out.vertical = v->as_string();
    if (const auto* v = root.find("callback_window")) out.callback_window = v->as_string("10:00-19:00 IST");

    std::vector<std::string> nums;
    if (const auto* slots = root.find("slots")) {
        if (slots->type == JsonValue::Type::Object) {
            for (const auto& kv : slots->obj_val) {
                const std::string val = kv.second.as_string();
                out.slots.emplace_back(kv.first, val);
                PreTtsFactsVerifier::extract_numbers_normalized(val, nums);
                for (const auto& n : nums) out.allowed_numbers.insert(n);
            }
        }
    }
    if (const auto* claims = root.find("approved_claims")) {
        if (claims->type == JsonValue::Type::Array) {
            for (const auto& c : claims->arr_val) {
                const std::string s = c.as_string();
                out.approved_claims.push_back(s);
                PreTtsFactsVerifier::extract_numbers_normalized(s, nums);
                for (const auto& n : nums) out.allowed_numbers.insert(n);
            }
        }
    }
    if (const auto* forb = root.find("forbidden_claims")) {
        if (forb->type == JsonValue::Type::Array) {
            for (const auto& c : forb->arr_val) {
                const std::string s = c.as_string();
                out.forbidden_claims.push_back(s);
                extract_forbidden_keywords(s, out.forbidden_keywords);
            }
        }
    }
    // Common small conversational counts allowed (1, 2, 10-19 clock range handled separately).
    out.allowed_numbers.insert("1");
    out.allowed_numbers.insert("2");
    return !out.pack_id.empty();
}

bool load_fact_pack_file(const std::string& path, FactPackData& out, std::string& err) {
    std::string raw;
    if (!read_file_to_string(path, raw)) {
        err = "cannot read fact pack file: " + path;
        return false;
    }
    return load_fact_pack_json(raw, out, err);
}

void PreTtsFactsVerifier::set_fact_pack(const FactPackData& pack) {
    pack_ = pack;
}

PreTtsFactsVerifier::VerifyResult PreTtsFactsVerifier::verify(
    const std::string& candidate_reply_utf8,
    const std::vector<std::string>& caller_history_utf8,
    const std::string& action_tag) const {
    const auto t0 = std::chrono::steady_clock::now();
    VerifyResult res{};

    const std::string ascii = to_ascii_lower_trim(devanagari_digits_to_ascii(candidate_reply_utf8));

    // 1. Check forbidden claim phrases.
    for (const auto& kw : pack_.forbidden_keywords) {
        if (!kw.empty() && ascii.find(kw) != std::string::npos) {
            res.matched_forbidden_claims.push_back(kw);
        }
    }

    // 2. Collect clock expressions (HH:MM or H am/pm) & validate TRAI 10:00-19:00 IST window.
    std::unordered_set<std::string> clock_tokens;
    for (size_t i = 0; i < ascii.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(ascii[i]))) continue;
        size_t j = i;
        while (j < ascii.size() && std::isdigit(static_cast<unsigned char>(ascii[j]))) ++j;
        if (j < ascii.size() && ascii[j] == ':' && j + 2 < ascii.size() &&
            std::isdigit(static_cast<unsigned char>(ascii[j + 1])) &&
            std::isdigit(static_cast<unsigned char>(ascii[j + 2]))) {
            const int hh = std::atoi(ascii.substr(i, j - i).c_str());
            const int mm = std::atoi(ascii.substr(j + 1, 2).c_str());
            const std::string hh_str = ascii.substr(i, j - i);
            const std::string mm_str = ascii.substr(j + 1, 2);
            clock_tokens.insert(hh_str);
            clock_tokens.insert(mm_str);

            size_t k = j + 3;
            while (k < ascii.size() && ascii[k] == ' ') ++k;
            int hh24 = hh;
            if (ascii.compare(k, 2, "pm") == 0 && hh < 12) hh24 += 12;
            else if (ascii.compare(k, 2, "am") == 0 && hh == 12) hh24 = 0;

            const bool is_callback_turn =
                action_tag.find("CALLBACK") != std::string::npos ||
                ascii.find("बजे") != std::string::npos ||
                ascii.find("ist") != std::string::npos ||
                ascii.find("कॉलबैक") != std::string::npos ||
                ascii.find("callback") != std::string::npos;
            if (is_callback_turn) {
                const int mins = hh24 * 60 + mm;
                if (mins < 10 * 60 || mins > 19 * 60) {
                    res.invalid_clock_times.push_back(ascii.substr(i, (j + 3) - i));
                }
            }
            i = j + 2;
        }
    }

    // 3. Collect caller-sourced numbers cleanly.
    std::unordered_set<std::string> allowed = pack_.allowed_numbers;
    std::vector<std::string> caller_nums;
    for (const auto& turn : caller_history_utf8) {
        extract_numbers_normalized(turn, caller_nums);
        for (const auto& n : caller_nums) allowed.insert(n);
    }
    // Numbers present inside clock tokens (like "10" / "00" / "30") are handled by clock validation.
    for (const auto& ct : clock_tokens) {
        allowed.insert(ct);
        allowed.insert(strip_trailing_zeros_num(ct));
    }

    // 4. Verify every non-clock number in candidate reply is grounded in [FACTS] or caller turns.
    std::vector<std::string> reply_nums;
    extract_numbers_normalized(candidate_reply_utf8, reply_nums);
    for (const auto& num : reply_nums) {
        if (allowed.find(num) == allowed.end()) {
            res.unsourced_numbers.push_back(num);
        }
    }

    if (!res.matched_forbidden_claims.empty()) {
        res.passed = false;
        res.reason = "forbidden_claim_matched";
    } else if (!res.invalid_clock_times.empty()) {
        res.passed = false;
        res.reason = "trai_window_violation_outside_10_to_19_ist";
    } else if (!res.unsourced_numbers.empty()) {
        res.passed = false;
        res.reason = "unsourced_number_not_in_facts_or_caller";
    } else {
        res.passed = true;
        res.reason = "ok";
    }
    res.latency_us = elapsed_us(t0);
    return res;
}

bool GuardrailsBundle::load_all(const std::string& guardrails_json_path,
                                const std::string& gbnf_path,
                                const std::string& facts_json_path,
                                std::string& err) {
    std::string raw_gr;
    if (!read_file_to_string(guardrails_json_path, raw_gr)) {
        err = "cannot read guardrails json: " + guardrails_json_path;
        return false;
    }
    JsonValue gr_root;
    if (!parse_json(raw_gr, gr_root, err)) {
        err = "guardrails json parse error: " + err;
        return false;
    }
    if (!dnc.load_from_guardrails_json(gr_root)) {
        err = "failed to load AhoCorasickDNC phrases";
        return false;
    }
    if (!roman_bias.load_from_guardrails_json(gr_root)) {
        err = "failed to load RomanHindiBiasTable";
        return false;
    }
    if (!gbnf.load_gbnf_file(gbnf_path)) {
        err = "failed to load GBNF grammar: " + gbnf_path;
        return false;
    }
    FactPackData pack;
    if (!load_fact_pack_file(facts_json_path, pack, err)) {
        return false;
    }
    pre_tts.set_fact_pack(pack);
    return true;
}

}  // namespace ubvy
