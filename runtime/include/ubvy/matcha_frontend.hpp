#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ubvy {

// Native C++20 port of `scripts/tts_text_frontend.py` (zero-espeak, zero-Python).
// Preserves Hindi retroflex flaps (ड़/ढ़) while normalizing loanword nuktas (फ़/ज़/क़/ख़/ग़/य़)
// and guarantees zero ASCII [A-Za-z] tokens reach Matcha-12M.
class MatchaTextFrontend {
public:
    static constexpr int64_t kPadId = 0;
    static constexpr int64_t kBosId = 1;
    static constexpr int64_t kEosId = 2;
    static constexpr int64_t kUnkId = 3;
    static constexpr int64_t kSpId = 4;

    MatchaTextFrontend();

    bool load_vocab_json(const std::string& path);
    bool load_lexicon_json(const std::string& path);

    static std::string integer_to_hindi_words(int64_t n);
    static std::string normalize_rasa_orthography(const std::string& utf8_text);
    static std::string english_word_to_devanagari(const std::string& raw_token);

    std::string normalize(const std::string& raw_utf8) const;
    std::vector<int64_t> encode(const std::string& raw_utf8,
                                bool intersperse_blank = true,
                                bool add_bos_eos = true) const;

    size_t lexicon_size() const noexcept { return lexicon_.size(); }
    size_t vocab_size() const noexcept { return token_to_id_.size(); }

private:
    std::unordered_map<uint32_t, int64_t> token_to_id_;
    std::unordered_map<std::string, std::string> lexicon_;
};

}  // namespace ubvy
