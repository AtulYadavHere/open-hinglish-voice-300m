#ifndef UBVY_HINDI_ITN_HPP
#define UBVY_HINDI_ITN_HPP

#include <string>

namespace ubvy {

// Deterministic <0.2 ms Hindi + English Inverse Text Normalization (ITN).
// Exact C++20 mirror of `scripts/hindi_itn.py`.
std::string normalize_itn(const std::string& text_utf8);

}  // namespace ubvy

#endif  // UBVY_HINDI_ITN_HPP
