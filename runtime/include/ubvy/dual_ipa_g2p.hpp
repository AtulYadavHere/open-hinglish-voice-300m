#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ubvy {

// Fixed 54-symbol IPA table matching scripts/dual_ipa_g2p.py 1:1.
inline constexpr size_t kIpaVocabSize = 54;
const std::vector<std::string>& ipa_symbols();
int32_t ipa_symbol_to_id(const std::string& sym) noexcept;

// Pre-G2P normalizer: cleans punctuation, collapses whitespace, applies Hindi/English ITN.
std::string pre_g2p_normalize(const std::string& raw_text_utf8);

// Devanagari word -> IPA (Choudhury & Basu + morphological prefix schwa-deletion blocking).
std::string devanagari_word_to_ipa(const std::string& word_utf8);

// Indian-English word -> IPA (/ʈ, ɖ, ʋ, eː, oː/, unaspirated /p, t̪, k/, B2B lexicon + rule fallback).
std::string indian_english_word_to_ipa(const std::string& word_ascii);

// Mixed Hinglish text -> unified IPA string.
std::string text_to_ipa(const std::string& text_utf8, bool run_pre_normalizer = true);

// Encodes text into Matcha-12M token IDs [<bos>=1, ..., <eos>=2].
std::vector<int32_t> encode_ipa_ids(const std::string& text_utf8, bool run_pre_normalizer = true);

struct MatchaG2pMetadata {
    static constexpr bool has_espeak = false;
    static constexpr int sample_rate_hz = 16000;
    static constexpr bool slaney_mel = true;
};

}  // namespace ubvy
