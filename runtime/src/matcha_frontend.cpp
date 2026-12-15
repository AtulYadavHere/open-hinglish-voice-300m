#include "ubvy/matcha_frontend.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <utility>

namespace ubvy {

namespace {

void append_utf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::vector<uint32_t> decode_utf8(const std::string& s) {
    std::vector<uint32_t> cps;
    cps.reserve(s.size());
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        const unsigned char b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80u) {
            cps.push_back(b0);
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n) {
            uint32_t cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            cps.push_back(cp);
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n) {
            uint32_t cp = ((b0 & 0x0Fu) << 12) |
                          ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                          (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            cps.push_back(cp);
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n) {
            uint32_t cp = ((b0 & 0x07u) << 18) |
                          ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                          ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                          (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
            cps.push_back(cp);
            i += 4;
        } else {
            ++i;
        }
    }
    return cps;
}

bool is_ascii_alpha(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

bool is_ascii_digit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

bool is_word_boundary_char(const std::string& s, size_t idx_before, size_t idx_after) noexcept {
    const bool prev_w = (idx_before > 0) &&
                        (is_ascii_alpha(s[idx_before - 1]) || is_ascii_digit(s[idx_before - 1]) ||
                         s[idx_before - 1] == '_');
    const bool next_w = (idx_after < s.size()) &&
                        (is_ascii_alpha(s[idx_after]) || is_ascii_digit(s[idx_after]) || s[idx_after] == '_');
    return !prev_w && !next_w;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

const char* const kHindi0To99[100] = {
    "शून्य", "एक", "दो", "तीन", "चार", "पाँच", "छह", "सात", "आठ", "नौ",
    "दस", "ग्यारह", "बारह", "तेरह", "चौदह", "पंद्रह", "सोलह", "सत्रह", "अठारह", "उन्नीस",
    "बीस", "इक्कीस", "बाईस", "तेईस", "चौबीस", "पच्चीस", "छब्बीस", "सत्ताईस", "अट्ठाईस", "उनतीस",
    "तीस", "इकतीस", "बत्तीस", "तैंतीस", "चौंतीस", "पैंतीस", "छत्तीस", "सैंतीस", "अड़तीस", "उनतालीस",
    "चालीस", "इकतालीस", "बयालीस", "तैंतालीस", "चवालीस", "पैंतालीस", "छियालीस", "सैंतालीस", "अड़तालीस", "उनचास",
    "पचास", "इक्यावन", "बावन", "तिरपन", "चौवन", "पचपन", "छप्पन", "सत्तावन", "अट्ठावन", "उनसठ",
    "साठ", "इकसठ", "बासठ", "तिरसठ", "चौंसठ", "पैंसठ", "छियासठ", "सड़सठ", "अड़सठ", "उनहत्तर",
    "सत्तर", "इकहत्तर", "बहत्तर", "तिहत्तर", "चौहत्तर", "पचहत्तर", "छिहत्तर", "सतहत्तर", "अठहत्तर", "उन्यासी",
    "अस्सी", "इक्यासी", "बयासी", "तिरासी", "चौरासी", "पचासी", "छियासी", "सतासी", "अठासी", "नवासी",
    "नब्बे", "इक्यानवे", "बानवे", "तिरानवे", "चौरानवे", "पचानवे", "छियानवे", "सत्तानवे", "अट्ठानवे", "निन्यानवे",
};

const char* const kLetterNamesHi[26] = {
    "ए", "बी", "सी", "डी", "ई", "एफ", "जी", "एच", "आई", "जे", "के", "एल", "एम",
    "एन", "ओ", "पी", "क्यू", "आर", "एस", "टी", "यू", "वी", "डब्ल्यू", "एक्स", "वाई", "जेड",
};

std::string num_str_to_hindi(const std::string& raw) {
    std::string clean;
    clean.reserve(raw.size());
    for (char c : raw) {
        if (c != ',') clean.push_back(c);
    }
    const size_t dot = clean.find('.');
    if (dot != std::string::npos) {
        const std::string ws = clean.substr(0, dot);
        const std::string fs = clean.substr(dot + 1);
        const int64_t whole_val = ws.empty() ? 0 : std::stoll(ws);
        std::string out = MatchaTextFrontend::integer_to_hindi_words(whole_val) + " दशमलव";
        for (char c : fs) {
            if (is_ascii_digit(c)) {
                out += " ";
                out += kHindi0To99[c - '0'];
            }
        }
        return out;
    }
    if (clean.size() >= 8) {
        std::string out;
        for (size_t i = 0; i < clean.size(); ++i) {
            if (i > 0) out += " ";
            out += kHindi0To99[clean[i] - '0'];
        }
        return out;
    }
    return MatchaTextFrontend::integer_to_hindi_words(clean.empty() ? 0 : std::stoll(clean));
}

bool parse_json_string(const std::string& text, size_t& i, std::string& out) {
    if (i >= text.size() || text[i] != '"') return false;
    ++i;
    out.clear();
    while (i < text.size()) {
        char c = text[i++];
        if (c == '"') return true;
        if (c == '\\' && i < text.size()) {
            char esc = text[i++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (i + 4 <= text.size()) {
                        uint32_t cp = static_cast<uint32_t>(std::stoul(text.substr(i, 4), nullptr, 16));
                        append_utf8(cp, out);
                        i += 4;
                    }
                    break;
                }
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

}  // namespace

MatchaTextFrontend::MatchaTextFrontend() {
    // 1. Canonical special + Devanagari + ASCII + punct IDs matching `tts_text_frontend.py` 1:1
    for (uint32_t cp = 0x0900; cp <= 0x097F; ++cp) {
        token_to_id_[cp] = 5 + static_cast<int64_t>(cp - 0x0900);
    }
    for (uint32_t cp = 'a'; cp <= 'z'; ++cp) {
        token_to_id_[cp] = 133 + static_cast<int64_t>(cp - 'a');
    }
    token_to_id_[static_cast<uint32_t>(',')] = 159;
    token_to_id_[static_cast<uint32_t>('.')] = 160;
    token_to_id_[static_cast<uint32_t>('?')] = 161;
    token_to_id_[static_cast<uint32_t>('!')] = 162;
    token_to_id_[0x0964u] = 163;  // ।
    token_to_id_[static_cast<uint32_t>('-')] = 164;

    // 2. Minimal core defaults if external JSON lexicon is absent in unit test environment
    lexicon_ = {
        {"whatsapp", "वॉट्सऐप"}, {"demo", "डेमो"}, {"link", "लिंक"}, {"order", "ऑर्डर"},
        {"tracking", "ट्रैकिंग"}, {"update", "अपडेट"}, {"price", "प्राइस"}, {"list", "लिस्ट"},
        {"confirm", "कन्फर्म"}, {"callback", "कॉलबैक"}, {"reminder", "रिमाइंडर"}, {"message", "मैसेज"},
        {"email", "ईमेल"}, {"check", "चेक"}, {"request", "रिक्वेस्ट"}, {"team", "टीम"},
        {"forward", "फॉरवर्ड"}, {"basic", "बेसिक"}, {"plan", "प्लान"}, {"sir", "सर"},
        {"free", "फ्री"}, {"minute", "मिनट"}, {"ubvy", "यू बी वी वाई"}, {"voice", "वॉइस"},
    };
}

bool MatchaTextFrontend::load_vocab_json(const std::string& path) {
    std::ifstream in(path);
    if (!in.good()) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string txt = ss.str();
    const size_t pos = txt.find("\"token_to_id\"");
    if (pos == std::string::npos) return false;
    const size_t brace = txt.find('{', pos);
    if (brace == std::string::npos) return false;

    std::unordered_map<uint32_t, int64_t> parsed;
    size_t i = brace + 1;
    while (i < txt.size()) {
        while (i < txt.size() && std::isspace(static_cast<unsigned char>(txt[i]))) ++i;
        if (i >= txt.size() || txt[i] == '}') break;
        if (txt[i] == ',') {
            ++i;
            continue;
        }
        std::string key;
        if (!parse_json_string(txt, i, key)) break;
        while (i < txt.size() && (txt[i] == ' ' || txt[i] == ':')) ++i;
        size_t num_end = i;
        while (num_end < txt.size() && (is_ascii_digit(txt[num_end]) || txt[num_end] == '-')) ++num_end;
        if (num_end > i) {
            const int64_t id = std::stoll(txt.substr(i, num_end - i));
            const auto cps = decode_utf8(key);
            if (cps.size() == 1) {
                parsed[cps[0]] = id;
            }
        }
        i = num_end;
    }
    if (!parsed.empty()) {
        token_to_id_ = std::move(parsed);
        return true;
    }
    return false;
}

bool MatchaTextFrontend::load_lexicon_json(const std::string& path) {
    std::ifstream in(path);
    if (!in.good()) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string txt = ss.str();
    const size_t brace = txt.find('{');
    if (brace == std::string::npos) return false;

    std::unordered_map<std::string, std::string> parsed;
    size_t i = brace + 1;
    while (i < txt.size()) {
        while (i < txt.size() && (std::isspace(static_cast<unsigned char>(txt[i])) || txt[i] == ',')) ++i;
        if (i >= txt.size() || txt[i] == '}') break;
        std::string key, val;
        if (!parse_json_string(txt, i, key)) break;
        while (i < txt.size() && (std::isspace(static_cast<unsigned char>(txt[i])) || txt[i] == ':')) ++i;
        if (!parse_json_string(txt, i, val)) break;
        for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        parsed[key] = normalize_rasa_orthography(val);
    }
    if (!parsed.empty()) {
        lexicon_ = std::move(parsed);
        return true;
    }
    return false;
}

std::string MatchaTextFrontend::integer_to_hindi_words(int64_t n) {
    if (n < 0) return "माइनस " + integer_to_hindi_words(-n);
    if (n < 100) return kHindi0To99[n];
    if (n >= 10000000LL) {
        const std::string s = std::to_string(n);
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (i > 0) out += " ";
            out += kHindi0To99[s[i] - '0'];
        }
        return out;
    }
    std::string out;
    auto push_part = [&out](const std::string& p) {
        if (!out.empty()) out += " ";
        out += p;
    };
    int64_t rem = n;
    const int64_t lakhs = rem / 100000LL;
    rem %= 100000LL;
    if (lakhs > 0) push_part(integer_to_hindi_words(lakhs) + " लाख");
    const int64_t thousands = rem / 1000LL;
    rem %= 1000LL;
    if (thousands > 0) push_part(integer_to_hindi_words(thousands) + " हजार");
    const int64_t hundreds = rem / 100LL;
    rem %= 100LL;
    if (hundreds > 0) push_part(std::string(kHindi0To99[hundreds]) + " सौ");
    if (rem > 0) push_part(kHindi0To99[rem]);
    return out;
}

std::string MatchaTextFrontend::normalize_rasa_orthography(const std::string& utf8_text) {
    const auto cps = decode_utf8(utf8_text);
    std::vector<uint32_t> out_cps;
    out_cps.reserve(cps.size());

    for (size_t i = 0; i < cps.size(); ++i) {
        const uint32_t cp = cps[i];
        // Collapse precomposed loanword nuktas (फ़->फ, ज़->ज, क़->क, ख़->ख, ग़->ग, य़->य)
        if (cp == 0x0958u) { out_cps.push_back(0x0915u); continue; }
        if (cp == 0x0959u) { out_cps.push_back(0x0916u); continue; }
        if (cp == 0x095Au) { out_cps.push_back(0x0917u); continue; }
        if (cp == 0x095Bu) { out_cps.push_back(0x091Cu); continue; }
        if (cp == 0x095Eu) { out_cps.push_back(0x092Bu); continue; }
        if (cp == 0x095Fu) { out_cps.push_back(0x092Fu); continue; }
        // Canonicalize precomposed ड़ / ढ़ -> ड+़ / ढ+़ (exact Rasa sequence, preserved!)
        if (cp == 0x095Cu) {
            out_cps.push_back(0x0921u);
            out_cps.push_back(0x093Cu);
            continue;
        }
        if (cp == 0x095Du) {
            out_cps.push_back(0x0922u);
            out_cps.push_back(0x093Cu);
            continue;
        }
        // Preserve ़ (U+093C) ONLY after ड (U+0921) or ढ (U+0922); drop loanword nukta on क/ख/ग/ज/फ/य
        if (cp == 0x093Cu && !out_cps.empty()) {
            const uint32_t prev = out_cps.back();
            if (prev == 0x0921u || prev == 0x0922u) {
                out_cps.push_back(cp);
            } else if (prev == 0x0915u || prev == 0x0916u || prev == 0x0917u ||
                       prev == 0x091Cu || prev == 0x092Bu || prev == 0x092Fu) {
                continue;
            } else {
                out_cps.push_back(cp);
            }
            continue;
        }
        out_cps.push_back(cp);
    }

    // Encode back to UTF-8 collapsing ASCII whitespace
    std::string raw;
    raw.reserve(utf8_text.size());
    bool prev_space = true;
    for (uint32_t cp : out_cps) {
        if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') {
            if (!prev_space) {
                raw.push_back(' ');
                prev_space = true;
            }
        } else {
            append_utf8(cp, raw);
            prev_space = false;
        }
    }
    if (!raw.empty() && raw.back() == ' ') raw.pop_back();
    return raw;
}

std::string MatchaTextFrontend::english_word_to_devanagari(const std::string& raw_token) {
    std::string alpha;
    bool all_upper = true;
    for (char c : raw_token) {
        if (is_ascii_alpha(c)) {
            if (c >= 'a' && c <= 'z') all_upper = false;
            alpha.push_back(c);
        }
    }
    if (alpha.empty()) return "";
    if (all_upper && alpha.size() <= 5) {
        std::string out;
        for (size_t i = 0; i < alpha.size(); ++i) {
            if (i > 0) out += " ";
            out += kLetterNamesHi[alpha[i] - 'A'];
        }
        return out;
    }

    std::string w;
    for (char c : alpha) w.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    static const std::pair<const char*, const char*> kSuffixRules[] = {
        {"ation", "एशन"}, {"tion", "शन"}, {"sion", "जन"}, {"cian", "शियन"}, {"logy", "लॉजी"},
        {"graphy", "ग्राफी"}, {"ment", "मेंट"}, {"ness", "नेस"}, {"less", "लेस"}, {"able", "एबल"},
        {"ible", "इबल"}, {"ship", "शिप"}, {"hood", "हुड"}, {"ward", "वर्ड"}, {"ful", "फुल"},
        {"ous", "अस"}, {"ing", "इंग"}, {"est", "एस्ट"}, {"ity", "इटी"},
    };
    std::string tail_dev;
    if (w.size() >= 6) {
        for (const auto& [suf, dev] : kSuffixRules) {
            const size_t sl = std::string(suf).size();
            if (w.size() - sl >= 2 && w.compare(w.size() - sl, sl, suf) == 0) {
                w.resize(w.size() - sl);
                tail_dev = dev;
                break;
            }
        }
    }

    std::string stem;
    for (size_t i = 0; i < w.size();) {
        if (i + 1 < w.size() && w[i] == w[i + 1] && w[i] != 'e' && w[i] != 'o') {
            stem.push_back(w[i]);
            i += 2;
        } else {
            stem.push_back(w[i]);
            i += 1;
        }
    }

    struct VRule { const char* g; const char* solo; const char* matra; };
    static const VRule kVowels[] = {
        {"ee", "ई", "ी"}, {"ea", "ई", "ी"}, {"ie", "ई", "ी"}, {"oo", "ऊ", "ू"},
        {"ew", "यू", "्यू"}, {"ai", "ए", "े"}, {"ay", "ए", "े"}, {"ei", "ए", "े"},
        {"ey", "ई", "ी"}, {"au", "ऑ", "ॉ"}, {"aw", "ऑ", "ॉ"}, {"oa", "ओ", "ो"},
        {"ou", "आउ", "ाउ"}, {"ow", "आउ", "ाउ"}, {"oi", "ऑय", "ॉय"}, {"oy", "ऑय", "ॉय"},
        {"a", "अ", "ा"}, {"e", "ए", "े"}, {"i", "इ", "ि"}, {"o", "ओ", "ो"}, {"u", "अ", "ु"},
    };
    static const std::pair<const char*, const char*> kDigraphs[] = {
        {"sh", "श"}, {"ch", "च"}, {"th", "थ"}, {"ph", "फ"}, {"bh", "भ"}, {"gh", "ग"},
        {"kh", "ख"}, {"dh", "ध"}, {"jh", "झ"}, {"wh", "व"}, {"qu", "क्व"}, {"ck", "क"},
        {"ng", "ंग"}, {"nk", "ंक"}, {"kn", "न"}, {"wr", "र"}, {"dg", "ज"}, {"tr", "ट्र"},
        {"dr", "ड्र"}, {"pr", "प्र"}, {"br", "ब्र"}, {"cr", "क्र"}, {"gr", "ग्र"}, {"fr", "फ्र"},
        {"st", "स्ट"}, {"sp", "स्प"}, {"sk", "स्क"}, {"sm", "स्म"}, {"sn", "स्न"}, {"sw", "स्व"},
        {"pl", "प्ल"}, {"bl", "ब्ल"}, {"cl", "क्ल"}, {"fl", "फ्ल"}, {"gl", "ग्ल"}, {"sl", "स्ल"},
    };
    static const char* kSingleCons[26] = {
        "", "ब", "क", "ड", "", "फ", "ग", "ह", "", "ज", "क", "ल", "म",
        "न", "", "प", "क", "र", "स", "ट", "", "व", "व", "क्स", "य", "ज",
    };

    bool has_earlier_vowel = false;
    for (size_t i = 0; i + 1 < stem.size(); ++i) {
        if (std::string("aeiou").find(stem[i]) != std::string::npos) {
            has_earlier_vowel = true;
            break;
        }
    }

    std::string out;
    bool has_cons = false;
    const size_t n = stem.size();
    for (size_t pos = 0; pos < n;) {
        if (pos + 1 == n && stem[pos] == 'e' && has_cons && has_earlier_vowel) break;
        if (pos + 1 == n && stem[pos] == 'y' && has_cons) {
            out += "ी";
            has_cons = false;
            ++pos;
            continue;
        }
        bool matched_v = false;
        for (const auto& vr : kVowels) {
            const size_t gl = std::string(vr.g).size();
            if (stem.compare(pos, gl, vr.g) == 0) {
                out += (has_cons ? vr.matra : vr.solo);
                has_cons = false;
                pos += gl;
                matched_v = true;
                break;
            }
        }
        if (matched_v) continue;

        bool matched_c = false;
        for (const auto& [cg, dev] : kDigraphs) {
            const size_t cl = std::string(cg).size();
            if (stem.compare(pos, cl, cg) == 0) {
                out += dev;
                has_cons = true;
                pos += cl;
                matched_c = true;
                break;
            }
        }
        if (matched_c) continue;

        const char ch = stem[pos];
        if (ch == 'c' && pos + 1 < n && (stem[pos + 1] == 'e' || stem[pos + 1] == 'i' || stem[pos + 1] == 'y')) {
            out += "स";
        } else if (ch == 'g' && pos + 1 < n && (stem[pos + 1] == 'e' || stem[pos + 1] == 'i' || stem[pos + 1] == 'y')) {
            out += "ज";
        } else if (ch >= 'a' && ch <= 'z' && kSingleCons[ch - 'a'][0] != '\0') {
            out += kSingleCons[ch - 'a'];
        }
        has_cons = true;
        ++pos;
    }

    return normalize_rasa_orthography(out + tail_dev);
}

std::string MatchaTextFrontend::normalize(const std::string& raw_utf8) const {
    std::string s = raw_utf8;
    s = replace_all(std::move(s), "\xE2\x80\x99", "'");
    s = replace_all(std::move(s), "\xE2\x80\x98", "'");
    s = replace_all(std::move(s), "\xE2\x80\x94", "-");
    s = replace_all(std::move(s), "\xE2\x80\x93", "-");

    // 1. Currency ₹3,500 -> तीन हजार पाँच सौ रुपये
    {
        const std::string rupee = "\xE2\x82\xB9";
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (s.compare(i, rupee.size(), rupee) == 0) {
                size_t j = i + rupee.size();
                while (j < s.size() && std::isspace(static_cast<unsigned char>(s[j]))) ++j;
                size_t num_start = j;
                while (j < s.size() && (is_ascii_digit(s[j]) || s[j] == ',')) ++j;
                if (j > num_start && j < s.size() && s[j] == '.') {
                    size_t f = j + 1;
                    while (f < s.size() && is_ascii_digit(s[f])) ++f;
                    if (f > j + 1) j = f;
                }
                if (j > num_start && is_ascii_digit(s[num_start])) {
                    out += num_str_to_hindi(s.substr(num_start, j - num_start)) + " रुपये";
                    i = j;
                    continue;
                }
            }
            out.push_back(s[i++]);
        }
        s = std::move(out);
    }

    // 2. Clock times \b(\d{1,2}):(\d{2})(?:\s*बजे)?
    {
        const std::string baje = "बजे";
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (is_ascii_digit(s[i]) && (i == 0 || (!is_ascii_alpha(s[i - 1]) && !is_ascii_digit(s[i - 1])))) {
                size_t h_end = i;
                while (h_end < s.size() && is_ascii_digit(s[h_end]) && (h_end - i) < 2) ++h_end;
                if (h_end < s.size() && s[h_end] == ':' && h_end + 2 < s.size() &&
                    is_ascii_digit(s[h_end + 1]) && is_ascii_digit(s[h_end + 2]) &&
                    (h_end + 3 >= s.size() || !is_ascii_digit(s[h_end + 3]))) {
                    const int64_t hh = std::stoll(s.substr(i, h_end - i));
                    const int64_t mm = std::stoll(s.substr(h_end + 1, 2));
                    size_t next_i = h_end + 3;
                    size_t sp = next_i;
                    while (sp < s.size() && std::isspace(static_cast<unsigned char>(s[sp]))) ++sp;
                    if (s.compare(sp, baje.size(), baje) == 0) {
                        next_i = sp + baje.size();
                    }
                    if (mm == 0) {
                        out += integer_to_hindi_words(hh) + " बजे";
                    } else {
                        out += integer_to_hindi_words(hh) + " बजकर " + integer_to_hindi_words(mm) + " मिनट";
                    }
                    i = next_i;
                    continue;
                }
            }
            out.push_back(s[i++]);
        }
        s = std::move(out);
    }

    // 3. Percentages ([\d,]+(?:\.\d+)?)\s*%
    {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (is_ascii_digit(s[i])) {
                size_t j = i;
                while (j < s.size() && (is_ascii_digit(s[j]) || s[j] == ',')) ++j;
                if (j < s.size() && s[j] == '.' && j + 1 < s.size() && is_ascii_digit(s[j + 1])) {
                    ++j;
                    while (j < s.size() && is_ascii_digit(s[j])) ++j;
                }
                size_t k = j;
                while (k < s.size() && std::isspace(static_cast<unsigned char>(s[k]))) ++k;
                if (k < s.size() && s[k] == '%') {
                    out += num_str_to_hindi(s.substr(i, j - i)) + " परसेंट";
                    i = k + 1;
                    continue;
                }
            }
            out.push_back(s[i++]);
        }
        s = std::move(out);
    }

    // 4. Remaining numbers \b\d+(?:,\d+)*(?:\.\d+)?\b
    {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (is_ascii_digit(s[i])) {
                size_t j = i;
                while (j < s.size() && (is_ascii_digit(s[j]) || s[j] == ',')) ++j;
                if (j < s.size() && s[j] == '.' && j + 1 < s.size() && is_ascii_digit(s[j + 1])) {
                    ++j;
                    while (j < s.size() && is_ascii_digit(s[j])) ++j;
                }
                if (is_ascii_digit(s[j - 1]) && is_word_boundary_char(s, i, j)) {
                    out += num_str_to_hindi(s.substr(i, j - i));
                    i = j;
                    continue;
                }
            }
            out.push_back(s[i++]);
        }
        s = std::move(out);
    }

    // 5. Hinglish English words -> lexicon lookup / acronym / phonetic Devanagari fallback
    {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (is_ascii_alpha(s[i])) {
                size_t j = i + 1;
                while (j < s.size()) {
                    if (is_ascii_alpha(s[j])) {
                        ++j;
                    } else if ((s[j] == '-' || s[j] == '\'') && j + 1 < s.size() && is_ascii_alpha(s[j + 1])) {
                        ++j;
                    } else {
                        break;
                    }
                }
                const std::string raw_orig = s.substr(i, j - i);
                std::string low;
                std::string stripped;
                std::string alpha_only;
                bool is_upper = true;
                for (char c : raw_orig) {
                    if (is_ascii_alpha(c)) {
                        if (c >= 'a' && c <= 'z') is_upper = false;
                        alpha_only.push_back(c);
                    }
                    char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    low.push_back(lc);
                    if (lc != '\'') stripped.push_back(lc);
                }
                if (is_upper && alpha_only.size() <= 5) {
                    auto it = lexicon_.find(low);
                    out += (it != lexicon_.end()) ? it->second : english_word_to_devanagari(raw_orig);
                } else if (auto it = lexicon_.find(low); it != lexicon_.end()) {
                    out += it->second;
                } else if (auto it2 = lexicon_.find(stripped); it2 != lexicon_.end()) {
                    out += it2->second;
                } else if (low.find('-') != std::string::npos) {
                    size_t ps = 0;
                    bool first = true;
                    while (ps <= low.size()) {
                        size_t d = low.find('-', ps);
                        std::string part = (d == std::string::npos) ? low.substr(ps) : low.substr(ps, d - ps);
                        std::string part_s;
                        for (char c : part) if (c != '\'') part_s.push_back(c);
                        if (!part.empty()) {
                            if (!first) out.push_back(' ');
                            first = false;
                            auto pit = lexicon_.find(part_s);
                            out += (pit != lexicon_.end()) ? pit->second : english_word_to_devanagari(part);
                        }
                        if (d == std::string::npos) break;
                        ps = d + 1;
                    }
                } else {
                    out += english_word_to_devanagari(raw_orig);
                }
                i = j;
                continue;
            }
            out.push_back(s[i++]);
        }
        s = std::move(out);
    }

    return normalize_rasa_orthography(s);
}

std::vector<int64_t> MatchaTextFrontend::encode(const std::string& raw_utf8,
                                                bool intersperse_blank,
                                                bool add_bos_eos) const {
    const std::string norm = normalize(raw_utf8);
    const auto cps = decode_utf8(norm);
    std::vector<int64_t> raw_ids;
    raw_ids.reserve(cps.size());
    for (uint32_t cp : cps) {
        if (cp == ' ') {
            if (raw_ids.empty() || raw_ids.back() != kSpId) {
                raw_ids.push_back(kSpId);
            }
        } else {
            auto it = token_to_id_.find(cp);
            if (it != token_to_id_.end()) {
                raw_ids.push_back(it->second);
            }
        }
    }

    std::vector<int64_t> seq;
    if (intersperse_blank) {
        seq.reserve(raw_ids.size() * 2 + 3);
        seq.push_back(kSpId);
        for (int64_t tid : raw_ids) {
            if (tid == kSpId) {
                if (seq.back() != kSpId) seq.push_back(kSpId);
            } else {
                seq.push_back(tid);
                seq.push_back(kSpId);
            }
        }
    } else {
        seq = std::move(raw_ids);
    }

    if (add_bos_eos) {
        std::vector<int64_t> full;
        full.reserve(seq.size() + 2);
        full.push_back(kBosId);
        full.insert(full.end(), seq.begin(), seq.end());
        full.push_back(kEosId);
        return full;
    }
    return seq;
}

}  // namespace ubvy
