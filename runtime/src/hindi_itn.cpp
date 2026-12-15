#include "ubvy/hindi_itn.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace ubvy {

namespace {

std::string replace_devanagari_digits(const std::string& in) {
  static const char* kDevaDigits[] = {"०", "१", "२", "३", "४", "५", "६", "७", "८", "९"};
  std::string out;
  out.reserve(in.size());
  size_t i = 0;
  while (i < in.size()) {
    bool replaced = false;
    for (int d = 0; d < 10; ++d) {
      const char* pat = kDevaDigits[d];
      if (in.compare(i, 3, pat) == 0) {
        out.push_back(static_cast<char>('0' + d));
        i += 3;
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      out.push_back(in[i]);
      ++i;
    }
  }
  return out;
}

bool is_ascii_digits(const std::string& s) {
  if (s.empty()) return false;
  bool seen_dot = false;
  bool seen_digit = false;
  for (char c : s) {
    if (c >= '0' && c <= '9') {
      seen_digit = true;
    } else if (c == '.' && !seen_dot) {
      seen_dot = true;
    } else {
      return false;
    }
  }
  return seen_digit;
}

std::string to_lower_ascii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

const std::unordered_map<std::string, int>& hindi_ones_tens() {
  static const std::unordered_map<std::string, int> m = {
      {"शून्य", 0}, {"सिफर", 0}, {"जीरो", 0}, {"एक", 1}, {"इक", 1}, {"दो", 2}, {"तीन", 3}, {"चार", 4},
      {"पांच", 5}, {"पाँच", 5}, {"छह", 6}, {"छः", 6}, {"सात", 7}, {"आठ", 8}, {"नौ", 9}, {"दस", 10},
      {"ग्यारह", 11}, {"बारह", 12}, {"तेरह", 13}, {"चौदह", 14}, {"पंद्रह", 15}, {"पन्द्रह", 15},
      {"सोलह", 16}, {"सत्रह", 17}, {"अठारह", 18}, {"अट्ठारह", 18}, {"उन्नीस", 19}, {"बीस", 20},
      {"इक्कीस", 21}, {"बाईस", 22}, {"तेईस", 23}, {"चौबीस", 24}, {"पच्चीस", 25}, {"छब्बीस", 26},
      {"सत्ताईस", 27}, {"अट्ठाईस", 28}, {"उनतीस", 29}, {"उन्तीस", 29}, {"तीस", 30},
      {"इकतीस", 31}, {"इकत्तीस", 31}, {"बत्तीस", 32}, {"तैंतीस", 33}, {"चौंतीस", 34}, {"पैंतीस", 35},
      {"छत्तीस", 36}, {"सैंतीस", 37}, {"अड़तीस", 38}, {"उनतालीस", 39}, {"चालीस", 40},
      {"इकतालीस", 41}, {"बयालीस", 42}, {"तैंतालीस", 43}, {"चवालीस", 44}, {"पैंतालीस", 45},
      {"छियालीस", 46}, {"सैंतालीस", 47}, {"अड़तालीस", 48}, {"उनचास", 49}, {"पचास", 50},
      {"इक्यावन", 51}, {"बावन", 52}, {"तिरेपन", 53}, {"तिरपन", 53}, {"चौवन", 54}, {"पचपन", 55},
      {"छप्पन", 56}, {"सत्तावन", 57}, {"अट्ठावन", 58}, {"उनसठ", 59}, {"साठ", 60},
      {"इकसठ", 61}, {"बासठ", 62}, {"तिरेसठ", 63}, {"तिरसठ", 63}, {"चौंसठ", 64}, {"पैंसठ", 65},
      {"छियासठ", 66}, {"सड़सठ", 67}, {"अड़सठ", 68}, {"उनहत्तर", 69}, {"सत्तर", 70},
      {"इकहत्तर", 71}, {"बहत्तर", 72}, {"तिहत्तर", 73}, {"चौहत्तर", 74}, {"पचहत्तर", 75},
      {"छिहत्तर", 76}, {"सतहत्तर", 77}, {"अठहत्तर", 78}, {"उनासी", 79}, {"उन्यासी", 79}, {"अस्सी", 80},
      {"इक्यासी", 81}, {"बयासी", 82}, {"तिरासी", 83}, {"चौरासी", 84}, {"पचासी", 85},
      {"छियासी", 86}, {"सतासी", 87}, {"अट्ठासी", 88}, {"नवासी", 89}, {"नब्बे", 90},
      {"इक्यानवे", 91}, {"बानवे", 92}, {"तिरानवे", 93}, {"चौरानवे", 94}, {"पचानवे", 95}, {"पच्यानवे", 95},
      {"छियानवे", 96}, {"सत्तानवे", 97}, {"अट्ठानवे", 98}, {"निन्यानवे", 99}, {"सौ", 100},
  };
  return m;
}

const std::unordered_map<std::string, double>& hindi_scales() {
  static const std::unordered_map<std::string, double> m = {
      {"सौ", 100.0}, {"हज़ार", 1000.0}, {"हजार", 1000.0}, {"लाख", 100000.0},
      {"करोड़", 10000000.0}, {"करोड", 10000000.0},
  };
  return m;
}

const std::unordered_map<std::string, double>& hindi_fracs() {
  static const std::unordered_map<std::string, double> m = {{"डेढ़", 1.5}, {"डेढ", 1.5}, {"ढाई", 2.5}};
  return m;
}

const std::unordered_map<std::string, double>& hindi_prefix_fracs() {
  static const std::unordered_map<std::string, double> m = {
      {"सवा", 0.25}, {"साढ़े", 0.50}, {"साढे", 0.50}, {"पौने", -0.25},
  };
  return m;
}

const std::unordered_map<std::string, int>& en_nums() {
  static const std::unordered_map<std::string, int> m = {
      {"zero", 0}, {"one", 1}, {"two", 2}, {"three", 3}, {"four", 4}, {"five", 5},
      {"six", 6}, {"seven", 7}, {"eight", 8}, {"nine", 9}, {"ten", 10},
      {"eleven", 11}, {"twelve", 12}, {"thirteen", 13}, {"fourteen", 14}, {"fifteen", 15},
      {"sixteen", 16}, {"seventeen", 17}, {"eighteen", 18}, {"nineteen", 19},
      {"twenty", 20}, {"thirty", 30}, {"forty", 40}, {"fifty", 50},
      {"sixty", 60}, {"seventy", 70}, {"eighty", 80}, {"ninety", 90},
  };
  return m;
}

const std::unordered_map<std::string, int>& en_scales() {
  static const std::unordered_map<std::string, int> m = {
      {"hundred", 100}, {"thousand", 1000}, {"lakh", 100000}, {"crore", 10000000},
  };
  return m;
}

std::string format_number_str(double val) {
  const double rounded = std::round(val);
  if (std::abs(val - rounded) < 1e-6) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(rounded));
    return buf;
  }
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.2f", val);
  std::string s(buf);
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

bool is_hi_num_tok(const std::string& t) {
  return hindi_ones_tens().count(t) || hindi_scales().count(t) ||
         hindi_fracs().count(t) || hindi_prefix_fracs().count(t) || is_ascii_digits(t);
}

bool parse_hindi_span(const std::vector<std::string>& words, size_t start, std::string& out_val, size_t& out_end) {
  const size_t n = words.size();
  size_t i = start;
  const auto& ones = hindi_ones_tens();
  const auto& scales = hindi_scales();
  const auto& fracs = hindi_fracs();
  const auto& pfx = hindi_prefix_fracs();

  if (is_ascii_digits(words[i]) && (i + 1 >= n || !scales.count(words[i + 1]))) return false;
  if (words[i] == "एक" && (i + 1 >= n || !scales.count(words[i + 1]))) return false;

  // Preserve clock half/quarter phrases like "साढ़े चार बजे" as "4:30 बजे", "पौने ग्यारह" -> "10:45"
  if (pfx.count(words[i]) && i + 1 < n && ones.count(words[i + 1])) {
    const bool followed_by_baje = (i + 2 < n && words[i + 2] == "बजे");
    const int base_h = ones.at(words[i + 1]);
    if ((followed_by_baje || words[i] == "पौने") && base_h >= 1 && base_h <= 12 &&
        (i + 2 >= n || !scales.count(words[i + 2]))) {
      const double d = pfx.at(words[i]);
      int hh = base_h;
      int mm = 0;
      if (d < 0.0) {
        hh = (base_h == 1) ? 12 : (base_h - 1);
        mm = 45;
      } else if (d == 0.5) {
        mm = 30;
      } else {
        mm = 15;
      }
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%d:%02d", hh, mm);
      out_val = buf;
      out_end = i + 2;
      return true;
    }
  }

  double total = 0.0;
  double current = 0.0;
  size_t consumed = 0;
  bool has_scale = false;

  while (i < n) {
    const std::string& tk = words[i];
    if (pfx.count(tk) && i + 1 < n &&
        (ones.count(words[i + 1]) || scales.count(words[i + 1]) || is_ascii_digits(words[i + 1]))) {
      const double delta = pfx.at(tk);
      const std::string& nxt = words[i + 1];
      if (scales.count(nxt)) {
        total += (1.0 + delta) * scales.at(nxt);
        has_scale = true;
        i += 2;
        consumed += 2;
        continue;
      }
      const double base = is_ascii_digits(nxt) ? std::stod(nxt) : static_cast<double>(ones.at(nxt));
      const double val = base + delta;
      if (i + 2 < n && scales.count(words[i + 2])) {
        total += val * scales.at(words[i + 2]);
        has_scale = true;
        i += 3;
        consumed += 3;
        continue;
      }
      current += val;
      i += 2;
      consumed += 2;
      continue;
    }

    if (fracs.count(tk)) {
      const double val = fracs.at(tk);
      if (i + 1 < n && scales.count(words[i + 1])) {
        total += val * scales.at(words[i + 1]);
        has_scale = true;
        i += 2;
        consumed += 2;
        continue;
      }
      current += val;
      ++i;
      ++consumed;
      continue;
    }

    if (is_ascii_digits(tk)) {
      if (i + 1 < n && scales.count(words[i + 1])) {
        current += std::stod(tk);
        ++i;
        ++consumed;
        continue;
      }
      break;
    }

    if (scales.count(tk)) {
      const double scale = scales.at(tk);
      has_scale = true;
      const double mult = (current > 0.0) ? current : 1.0;
      if (scale >= 1000.0) {
        total += mult * scale;
        current = 0.0;
      } else {
        current = mult * scale;
      }
      ++i;
      ++consumed;
      continue;
    }

    if (ones.count(tk)) {
      const double val = static_cast<double>(ones.at(tk));
      if (current > 0.0 && !has_scale) break;
      current += val;
      ++i;
      ++consumed;
      continue;
    }

    break;
  }

  if (consumed == 0) return false;
  out_val = format_number_str(total + current);
  out_end = start + consumed;
  return true;
}

bool parse_english_span(const std::vector<std::string>& words, size_t start, std::string& out_val, size_t& out_end) {
  const size_t n = words.size();
  const auto& nums = en_nums();
  const auto& scales = en_scales();
  const std::string first_low = to_lower_ascii(words[start]);
  if (first_low == "one" && (start + 1 >= n || !scales.count(to_lower_ascii(words[start + 1])))) {
    return false;
  }
  long long total = 0;
  long long current = 0;
  size_t consumed = 0;
  size_t i = start;
  while (i < n) {
    const std::string wl = to_lower_ascii(words[i]);
    if (nums.count(wl)) {
      current += nums.at(wl);
      ++i;
      ++consumed;
    } else if (scales.count(wl)) {
      const long long scale = scales.at(wl);
      const long long mult = (current > 0) ? current : 1;
      if (scale >= 1000) {
        total += mult * scale;
        current = 0;
      } else {
        current = mult * scale;
      }
      ++i;
      ++consumed;
    } else {
      break;
    }
  }
  if (consumed == 0) return false;
  out_val = std::to_string(total + current);
  out_end = start + consumed;
  return true;
}

bool ends_with_punc(const std::string& tok, std::string& word, std::string& punc) {
  if (tok.size() > 3 && tok.compare(tok.size() - 3, 3, "।") == 0) {
    word = tok.substr(0, tok.size() - 3);
    punc = "।";
    return true;
  }
  if (tok.size() > 1) {
    const char last = tok.back();
    if (last == ',' || last == '.' || last == '?' || last == '!') {
      word = tok.substr(0, tok.size() - 1);
      punc.assign(1, last);
      return true;
    }
  }
  word = tok;
  punc.clear();
  return false;
}

}  // namespace

std::string normalize_itn(const std::string& text_utf8) {
  if (text_utf8.empty()) return text_utf8;
  const std::string norm = replace_devanagari_digits(text_utf8);

  std::vector<std::string> words;
  std::vector<std::string> puncs;
  size_t pos = 0;
  while (pos < norm.size()) {
    while (pos < norm.size() && (norm[pos] == ' ' || norm[pos] == '\t' || norm[pos] == '\n' || norm[pos] == '\r')) {
      ++pos;
    }
    if (pos >= norm.size()) break;
    size_t end = pos;
    while (end < norm.size() && norm[end] != ' ' && norm[end] != '\t' && norm[end] != '\n' && norm[end] != '\r') {
      ++end;
    }
    std::string w, p;
    ends_with_punc(norm.substr(pos, end - pos), w, p);
    words.push_back(std::move(w));
    puncs.push_back(std::move(p));
    pos = end;
  }

  std::vector<std::string> out_toks;
  out_toks.reserve(words.size());
  size_t i = 0;
  while (i < words.size()) {
    const std::string& w = words[i];
    const std::string wl = to_lower_ascii(w);
    std::string val;
    size_t next_i = i;
    if (is_hi_num_tok(w) && parse_hindi_span(words, i, val, next_i)) {
      out_toks.push_back(val + puncs[next_i - 1]);
      i = next_i;
      continue;
    }
    if ((en_nums().count(wl) || en_scales().count(wl)) && parse_english_span(words, i, val, next_i)) {
      out_toks.push_back(val + puncs[next_i - 1]);
      i = next_i;
      continue;
    }
    out_toks.push_back(w + puncs[i]);
    ++i;
  }

  // Unit & currency post-pass (e.g. "3500 रुपये" -> "₹3500", "20 परसेंट" -> "20%")
  std::vector<std::string> merged;
  for (size_t k = 0; k < out_toks.size(); ++k) {
    std::string cw, cp;
    ends_with_punc(out_toks[k], cw, cp);
    if (k + 1 < out_toks.size() && is_ascii_digits(cw) && cp.empty()) {
      std::string nw, np;
      ends_with_punc(out_toks[k + 1], nw, np);
      const std::string nwl = to_lower_ascii(nw);
      if (nw == "रुपये" || nw == "रुपए" || nw == "रुपया" || nw == "रु" || nwl == "rupees" || nwl == "rupee" || nwl == "rs") {
        merged.push_back("₹" + cw + np);
        ++k;
        continue;
      }
      if (nw == "प्रतिशत" || nw == "फ़ीसदी" || nw == "फीसदी" || nw == "परसेंट" || nwl == "percent") {
        merged.push_back(cw + "%" + np);
        ++k;
        continue;
      }
      if (nw == "किलोवाट" || nwl == "kw") {
        merged.push_back(cw + " kW" + np);
        ++k;
        continue;
      }
      if (nwl == "sqft") {
        merged.push_back(cw + " sq ft" + np);
        ++k;
        continue;
      }
      if (nwl == "am") {
        merged.push_back(cw + " AM" + np);
        ++k;
        continue;
      }
      if (nwl == "pm") {
        merged.push_back(cw + " PM" + np);
        ++k;
        continue;
      }
    }
    merged.push_back(out_toks[k]);
  }

  std::string res;
  for (size_t k = 0; k < merged.size(); ++k) {
    if (k > 0) res.push_back(' ');
    res += merged[k];
  }
  return res;
}

}  // namespace ubvy
