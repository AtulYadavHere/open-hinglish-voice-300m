#include "ubvy/dual_ipa_g2p.hpp"
#include "ubvy/hindi_itn.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <unordered_map>

namespace ubvy {

namespace {

// Exact 54-entry IPA_SYMBOLS matching scripts/dual_ipa_g2p.py line 411.
const std::vector<std::string>& get_symbols_vec() {
    static const std::vector<std::string> kSyms = {
        "<pad>", "<bos>", "<eos>", " ", ".", ",", "!", "?",
        "ə", "ɑ", "ɪ", "i", "ʊ", "u", "e", "ɛ", "o", "ɔ", "ː", "̃",
        "k", "ɡ", "ŋ", "t", "d", "n", "p", "b", "m", "j", "r", "l", "ʋ", "ʃ", "ʂ", "s", "ɦ",
        "q", "x", "ɣ", "z", "ɽ", "f", "ʈ", "ɖ", "ɳ", "ɲ", "ʰ", "ʱ", "̪", "͡", "æ", "ʒ", "a",
    };
    return kSyms;
}

const std::unordered_map<std::string, int32_t>& get_sym_map() {
    static const auto* kMap = []() {
        auto* m = new std::unordered_map<std::string, int32_t>();
        const auto& syms = get_symbols_vec();
        for (size_t i = 0; i < syms.size(); ++i) {
            (*m)[syms[i]] = static_cast<int32_t>(i);
        }
        return m;
    }();
    return *kMap;
}

struct Utf8Cp {
    uint32_t cp = 0;
    std::string bytes;
};

std::vector<Utf8Cp> split_utf8(const std::string& s) {
    std::vector<Utf8Cp> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char b0 = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        uint32_t cp = b0;
        if ((b0 & 0x80u) == 0u) {
            len = 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            len = 2;
            cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            len = 3;
            cp = ((b0 & 0x0Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            len = 4;
            cp = ((b0 & 0x07u) << 18) |
                 ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
        }
        out.push_back(Utf8Cp{cp, s.substr(i, len)});
        i += len;
    }
    return out;
}

bool is_devanagari(uint32_t cp) noexcept {
    return cp >= 0x0900u && cp <= 0x097Fu;
}

const std::unordered_map<std::string, std::string>& deva_vowels() {
    static const std::unordered_map<std::string, std::string> m = {
        {"अ", "ə"}, {"आ", "ɑː"}, {"इ", "ɪ"}, {"ई", "iː"}, {"उ", "ʊ"}, {"ऊ", "uː"},
        {"ऋ", "rɪ"}, {"ए", "eː"}, {"ऐ", "ɛː"}, {"ओ", "oː"}, {"औ", "ɔː"}, {"ऑ", "ɔ"}, {"ऍ", "ɛ"},
    };
    return m;
}

const std::unordered_map<std::string, std::string>& deva_matras() {
    static const std::unordered_map<std::string, std::string> m = {
        {"ा", "ɑː"}, {"ि", "ɪ"}, {"ी", "iː"}, {"ु", "ʊ"}, {"ू", "uː"}, {"ृ", "rɪ"},
        {"े", "eː"}, {"ै", "ɛː"}, {"ो", "oː"}, {"ौ", "ɔː"}, {"ॉ", "ɔ"}, {"ॅ", "ɛ"},
    };
    return m;
}

const std::unordered_map<std::string, std::string>& deva_consonants() {
    static const std::unordered_map<std::string, std::string> m = {
        {"क", "k"}, {"ख", "kʰ"}, {"ग", "ɡ"}, {"घ", "ɡʱ"}, {"ङ", "ŋ"},
        {"च", "t͡ʃ"}, {"छ", "t͡ʃʰ"}, {"ज", "d͡ʒ"}, {"झ", "d͡ʒʱ"}, {"ञ", "ɲ"},
        {"ट", "ʈ"}, {"ठ", "ʈʰ"}, {"ड", "ɖ"}, {"ढ", "ɖʱ"}, {"ण", "ɳ"},
        {"त", "t̪"}, {"थ", "t̪ʰ"}, {"द", "d̪"}, {"ध", "d̪ʱ"}, {"न", "n̪"},
        {"प", "p"}, {"फ", "pʰ"}, {"ब", "b"}, {"भ", "bʱ"}, {"म", "m"},
        {"य", "j"}, {"र", "r"}, {"ल", "l"}, {"व", "ʋ"},
        {"श", "ʃ"}, {"ष", "ʂ"}, {"स", "s"}, {"ह", "ɦ"},
        {"क़", "q"}, {"ख़", "x"}, {"ग़", "ɣ"}, {"ज़", "z"}, {"ड़", "ɽ"}, {"ढ़", "ɽʱ"}, {"फ़", "f"},
    };
    return m;
}

const std::unordered_map<std::string, std::string>& nukta_merge() {
    static const std::unordered_map<std::string, std::string> m = {
        {"क", "क़"}, {"ख", "ख़"}, {"ग", "ग़"}, {"ज", "ज़"}, {"ड", "ड़"}, {"ढ", "ढ़"}, {"फ", "फ़"},
    };
    return m;
}

const std::unordered_map<std::string, std::string>& nasal_assim() {
    static const std::unordered_map<std::string, std::string> m = {
        {"क", "ŋ"}, {"ख", "ŋ"}, {"ग", "ŋ"}, {"घ", "ŋ"},
        {"च", "ɲ"}, {"छ", "ɲ"}, {"ज", "ɲ"}, {"झ", "ɲ"},
        {"ट", "ɳ"}, {"ठ", "ɳ"}, {"ड", "ɳ"}, {"ढ", "ɳ"}, {"ण", "ɳ"},
        {"त", "n̪"}, {"थ", "n̪"}, {"द", "n̪"}, {"ध", "n̪"}, {"न", "n̪"},
        {"प", "m"}, {"फ", "m"}, {"ब", "m"}, {"भ", "m"}, {"म", "m"},
    };
    return m;
}

// Morphological prefixes where root-initial consonant schwa deletion should be blocked
// (e.g. असमान -> अ + समान, बेवजह -> बे + वजह, अनबन -> अन + बन, सपरिवार -> स + परिवार).
size_t detect_morph_prefix_unit_boundary(const std::vector<std::string>& chars) {
    struct PrefixSpec {
        std::vector<std::string> glyphs;
        size_t block_after_unit_idx;  // Do not delete schwa at unit index == this boundary
        size_t min_total_chars;
    };
    static const std::vector<PrefixSpec> kPrefixes = {
        {{"अ", "न"}, 1, 4},   // अनगिनत, अनपढ़
        {{"अ"}, 1, 4},        // असमान, असफल, असमय
        {{"स"}, 1, 4},        // सपरिवार
        {{"ब", "े"}, 1, 4},   // बेवजह (keep व schwa after बे)
        {{"न", "ा"}, 1, 4},   // नासमझ
    };
    for (const auto& p : kPrefixes) {
        if (chars.size() < p.min_total_chars) continue;
        bool match = true;
        for (size_t i = 0; i < p.glyphs.size(); ++i) {
            if (chars[i] != p.glyphs[i]) {
                match = false;
                break;
            }
        }
        if (match) return p.block_after_unit_idx;
    }
    return static_cast<size_t>(-1);
}

const std::unordered_map<std::string, std::string>& indian_b2b_lexicon() {
    static const std::unordered_map<std::string, std::string> m = {
        {"zero", "ziːroː"}, {"one", "ʋən"}, {"two", "t̪uː"}, {"three", "t̪ʰriː"}, {"four", "foːr"},
        {"five", "faɪʋ"}, {"six", "sɪks"}, {"seven", "sɛʋən"}, {"eight", "eːʈ"}, {"nine", "naɪn"}, {"ten", "t̪ɛn"},
        {"eleven", "ɪlɛʋən"}, {"twelve", "t̪ʋɛlʋ"}, {"thirteen", "t̪ʰərtiːn"}, {"fourteen", "foːrtiːn"},
        {"fifteen", "fɪftiːn"}, {"sixteen", "sɪkst̪iːn"}, {"seventeen", "sɛʋənt̪iːn"}, {"eighteen", "eːʈiːn"},
        {"nineteen", "naɪnt̪iːn"}, {"twenty", "t̪ʋɛnt̪iː"}, {"thirty", "t̪ʰərt̪iː"}, {"forty", "foːrt̪iː"},
        {"fifty", "fɪft̪iː"}, {"sixty", "sɪkst̪iː"}, {"seventy", "sɛʋənt̪iː"}, {"eighty", "eːʈiː"},
        {"ninety", "naɪnt̪iː"}, {"hundred", "ɦənɖrɛɖ"}, {"thousand", "t̪ʰaʊzənɖ"}, {"lakh", "lɑːkʰ"},
        {"lakhs", "lɑːkʰs"}, {"crore", "kroːr"}, {"crores", "kroːrz"}, {"million", "mɪljən"},
        {"first", "fərst̪"}, {"second", "sɛkənɖ"}, {"third", "t̪ʰərɖ"}, {"half", "ɦɑːf"}, {"quarter", "kʋɔːrt̪ər"},
        {"double", "ɖəbəl"}, {"triple", "t̪rɪpəl"}, {"single", "sɪŋɡəl"}, {"per", "pər"}, {"percent", "pərsɛnt̪"},
        {"percentage", "pərsɛnt̪eːd͡ʒ"}, {"plus", "pləs"}, {"minus", "maɪnəs"}, {"rupees", "ruːpiːz"}, {"rupee", "ruːpiː"},
        {"paisa", "pɛːsɑː"}, {"paise", "pɛːseː"}, {"inr", "aɪ ɛn ɑːr"},
        {"am", "eː ɛm"}, {"pm", "piː ɛm"}, {"morning", "mɔːrnɪŋ"}, {"afternoon", "ɑːft̪ərnuːn"}, {"evening", "iːʋnɪŋ"},
        {"today", "ʈʊɖeː"}, {"tomorrow", "ʈʊmɔːroː"}, {"tonight", "ʈʊnaɪʈ"}, {"yesterday", "jɛst̪ərɖeː"},
        {"monday", "mənɖeː"}, {"tuesday", "t̪juːzɖeː"}, {"wednesday", "ʋɛnzd̪eː"}, {"thursday", "t̪ʰərzɖeː"},
        {"friday", "fraɪɖeː"}, {"saturday", "sæʈərɖeː"}, {"sunday", "sənɖeː"},
        {"minute", "mɪnɪʈ"}, {"minutes", "mɪnɪʈs"}, {"min", "mɪn"}, {"mins", "mɪnz"}, {"hour", "aʊər"}, {"hours", "aʊərz"},
        {"hr", "aʊər"}, {"day", "ɖeː"}, {"days", "ɖeːz"}, {"week", "ʋiːk"}, {"weeks", "ʋiːks"},
        {"month", "mənt̪ʰ"}, {"months", "mənt̪ʰs"}, {"mo", "mənt̪ʰ"}, {"year", "jɪər"}, {"years", "jɪərz"}, {"yr", "jɪər"},
        {"call", "kɔːl"}, {"called", "kɔːlɖ"}, {"calling", "kɔːlɪŋ"}, {"calls", "kɔːlz"},
        {"callback", "kɔːlbæk"}, {"demo", "ɖɛmoː"}, {"demos", "ɖɛmoːz"}, {"slot", "slɔʈ"}, {"slots", "slɔʈs"},
        {"schedule", "ʃɛɖjuːl"}, {"scheduled", "ʃɛɖjuːlɖ"}, {"confirm", "kənfərm"}, {"confirmed", "kənfərmɖ"},
        {"cancel", "kænsəl"}, {"reschedule", "riːʃɛɖjuːl"}, {"book", "bʊk"}, {"booked", "bʊkɖ"}, {"booking", "bʊkɪŋ"},
        {"whatsapp", "ʋɔʈsæp"}, {"brochure", "broːʃər"}, {"quote", "kʋoːʈ"}, {"quotation", "kʋoːʈeːʃən"},
        {"video", "ʋɪɖɪjoː"}, {"audio", "ɔːɖɪjoː"}, {"pdf", "piː ɖiː ɛf"}, {"link", "lɪŋk"}, {"sheet", "ʃiːʈ"},
        {"dnd", "ɖiː ɛn ɖiː"}, {"dnc", "ɖiː ɛn siː"}, {"trai", "ʈraɪ"}, {"unsubscribe", "ənsəbskraɪb"},
        {"number", "nəmbər"}, {"numbers", "nəmbərz"}, {"wrong", "rɔŋ"}, {"busy", "bɪziː"}, {"hold", "ɦoːlɖ"},
        {"transfer", "ʈrɑːnsfər"}, {"senior", "siːnɪjər"}, {"specialist", "spɛʃəlɪst̪"}, {"executive", "ɛɡzɛkjʊʈɪʋ"},
        {"sir", "sər"}, {"madam", "mæɖəm"}, {"ma'am", "mæm"}, {"mam", "mæm"}, {"hello", "ɦɛloː"}, {"hi", "ɦaɪ"},
        {"ok", "oːkeː"}, {"okay", "oːkeː"}, {"yes", "jɛs"}, {"no", "noː"}, {"please", "pliːz"}, {"sorry", "sɔːriː"},
        {"thank", "t̪ʰæŋk"}, {"thanks", "t̪ʰæŋks"}, {"welcome", "ʋɛlkəm"}, {"good", "ɡʊɖ"}, {"great", "ɡreːʈ"},
        {"ai", "eː aɪ"}, {"bot", "bɔʈ"}, {"robot", "roːbɔʈ"}, {"virtual", "ʋərtʃʊəl"}, {"assistant", "əsɪst̪ənt̪"},
        {"voice", "ʋɔɪs"}, {"automated", "ɔːʈoːmeːʈɛɖ"}, {"human", "ɦjuːmən"}, {"person", "pərsən"}, {"real", "rɪjəl"},
        {"team", "ʈiːm"}, {"staff", "st̪ɑːf"}, {"owner", "oːnər"}, {"partner", "pɑːrʈnər"}, {"director", "ɖaɪrɛkʈər"},
        {"manager", "mænɛd͡ʒər"}, {"doctor", "ɖɔkʈər"}, {"doctors", "ɖɔkʈərz"}, {"sirji", "sərd͡ʒiː"},
        {"business", "bɪznɛs"}, {"company", "kəmpəniː"}, {"software", "sɔfʈʋɛər"}, {"cloud", "klaʊɖ"}, {"system", "sɪst̪əm"},
        {"systems", "sɪst̪əmz"}, {"platform", "plæʈfɔːrm"}, {"service", "sərʋɪs"}, {"services", "sərʋɪsɪz"},
        {"support", "səpɔːrʈ"}, {"setup", "sɛʈəp"}, {"install", "ɪnst̪ɔːl"}, {"installed", "ɪnst̪ɔːlɖ"},
        {"installation", "ɪnst̪əleːʃən"}, {"upgrade", "əpɡreːɖ"}, {"plan", "plæn"}, {"plans", "plænz"},
        {"basic", "beːsɪk"}, {"starter", "st̪ɑːrʈər"}, {"growth", "ɡroːt̪ʰ"}, {"pro", "proː"}, {"solo", "soːloː"},
        {"enterprise", "ɛnt̪ərpraɪz"}, {"custom", "kəst̪əm"}, {"package", "pækɛd͡ʒ"}, {"pack", "pæk"},
        {"price", "praɪs"}, {"pricing", "praɪsɪŋ"}, {"rate", "reːʈ"}, {"rates", "reːʈs"}, {"cost", "kɔst̪"},
        {"budget", "bəd͡ʒɛʈ"}, {"fee", "fiː"}, {"fees", "fiːz"}, {"charge", "tʃɑːrd͡ʒ"}, {"charges", "tʃɑːrd͡ʒɪz"},
        {"billing", "bɪlɪŋ"}, {"invoice", "ɪnʋɔɪs"}, {"gst", "d͡ʒiː ɛs ʈiː"}, {"tax", "t̪æks"},
        {"emi", "iː ɛm aɪ"}, {"loan", "loːn"}, {"bank", "bæŋk"}, {"payment", "peːmənt̪"}, {"paid", "peːɖ"},
        {"free", "friː"}, {"trial", "ʈraɪəl"}, {"offer", "ɔfər"}, {"discount", "ɖɪskaʊnt̪"}, {"off", "ɔf"},
        {"waived", "ʋeːʋɖ"}, {"annual", "ænjʊəl"}, {"monthly", "mənt̪ʰliː"}, {"onetime", "ʋənʈaɪm"}, {"valid", "ʋælɪɖ"},
        {"warranty", "ʋɔrənt̪iː"}, {"guarantee", "ɡærənt̪iː"}, {"amc", "eː ɛm siː"}, {"sla", "ɛs ɛl eː"},
        {"roi", "ɑːr oː aɪ"}, {"payback", "peːbæk"}, {"saving", "seːʋɪŋ"}, {"savings", "seːʋɪŋz"}, {"profit", "prɔfɪʈ"},
        {"dashboard", "ɖæʃboːrɖ"}, {"analytics", "ænəlɪʈɪks"}, {"report", "rɪpoːrʈ"}, {"reports", "rɪpoːrʈs"},
        {"alert", "ələrt̪"}, {"alerts", "ələrt̪s"}, {"reminder", "rɪmaɪnɖər"}, {"reminders", "rɪmaɪnɖərz"},
        {"auto", "ɔːʈoː"}, {"automatic", "ɔːʈoːmæʈɪk"}, {"manual", "mænjʊəl"}, {"offline", "ɔflaɪn"}, {"online", "ɔnlaɪn"},
        {"backup", "bækəp"}, {"data", "ɖeːʈɑː"}, {"database", "ɖeːʈɑːbeːs"}, {"excel", "ɛksɛl"},
        {"migration", "maɪɡreːʃən"}, {"export", "ɛkspɔːrʈ"}, {"import", "ɪmpoːrʈ"}, {"sync", "sɪŋk"}, {"synced", "sɪŋkɖ"},
        {"mobile", "moːbaɪl"}, {"app", "æp"}, {"desktop", "ɖɛskʈɔp"}, {"portal", "poːrʈəl"}, {"api", "eː piː aɪ"},
        {"crm", "siː ɑːr ɛm"}, {"lms", "ɛl ɛm ɛs"}, {"emr", "iː ɛm ɑːr"}, {"lims", "ɛl aɪ ɛm ɛs"}, {"erp", "iː ɑːr piː"},
        {"sms", "ɛs ɛm ɛs"}, {"email", "iːmeːl"}, {"qr", "kjuː ɑːr"}, {"barcode", "bɑːrkoːɖ"}, {"audit", "ɔːɖɪʈ"},
        {"trail", "ʈreːl"}, {"tracking", "ʈrækɪŋ"}, {"track", "ʈræk"}, {"remote", "rɪmoːʈ"}, {"access", "æksɛs"},
        {"account", "əkaʊnt̪"}, {"accounts", "əkaʊnt̪s"}, {"branch", "brɑːntʃ"}, {"branches", "brɑːntʃɪz"},
        {"center", "sɛnt̪ər"}, {"centre", "sɛnt̪ər"}, {"head", "ɦɛɖ"}, {"admin", "æɖmɪn"}, {"franchise", "fræntʃaɪz"},
        {"vendor", "ʋɛnɖər"}, {"client", "klaɪənt̪"}, {"clients", "klaɪənt̪s"}, {"customer", "kəst̪əmər"},
        {"pathology", "pæt̪ʰɔləd͡ʒiː"}, {"diagnostic", "ɖaɪəɡnɔst̪ɪk"}, {"lab", "læb"}, {"labs", "læbz"},
        {"nabl", "ɛn eː biː ɛl"}, {"analyzer", "ænəlaɪzər"}, {"analyzers", "ænəlaɪzərz"}, {"interface", "ɪnt̪ərfeːs"},
        {"interfacing", "ɪnt̪ərfeːsɪŋ"}, {"patient", "peːʃənt̪"}, {"patients", "peːʃənt̪s"}, {"test", "ʈɛst̪"}, {"tests", "ʈɛst̪s"},
        {"cbc", "siː biː siː"}, {"lft", "ɛl ɛf ʈiː"}, {"sample", "sæmpəl"}, {"samples", "sæmpəlz"}, {"machine", "məʃiːn"},
        {"dental", "ɖɛnt̪əl"}, {"clinic", "klɪnɪk"}, {"clinics", "klɪnɪks"}, {"dentist", "ɖɛnt̪ɪst̪"}, {"mds", "ɛm ɖiː ɛs"},
        {"chair", "tʃɛər"}, {"chairs", "tʃɛərz"}, {"tooth", "ʈuːt̪ʰ"}, {"charting", "tʃɑːrʈɪŋ"}, {"consent", "kənsɛnt̪"},
        {"crown", "kraʊn"}, {"aligner", "əlaɪnər"}, {"implant", "ɪmplɑːnt̪"}, {"opd", "oː piː ɖiː"}, {"xray", "ɛksreː"},
        {"recall", "riːkɔːl"}, {"recalls", "riːkɔːlz"}, {"treatment", "ʈriːʈmənt̪"}, {"hospital", "ɦɔspɪʈəl"},
        {"solar", "soːlər"}, {"epc", "iː piː siː"}, {"rooftop", "ruːfʈɔp"}, {"panel", "pænəl"}, {"panels", "pænəlz"},
        {"inverter", "ɪnʋərʈər"}, {"kw", "keː ɖəbljuː"}, {"kva", "keː ʋiː eː"}, {"mw", "ɛm ɖəbljuː"}, {"unit", "juːnɪʈ"},
        {"units", "juːnɪʈs"}, {"ongrid", "ɔnɡrɪɖ"}, {"net", "nɛʈ"}, {"metering", "miːʈərɪŋ"}, {"discom", "ɖɪskɔm"},
        {"ceig", "siː iː aɪ d͡ʒiː"}, {"subsidy", "səbsɪɖiː"}, {"capex", "kæpɛks"}, {"opex", "oːpɛks"},
        {"commercial", "kəmərʃɪəl"}, {"industrial", "ɪnɖəst̪rɪəl"}, {"factory", "fækʈriː"}, {"warehouse", "ʋɛərɦaʊs"},
        {"cold", "koːlɖ"}, {"storage", "st̪oːrɛd͡ʒ"}, {"diesel", "ɖiːzəl"}, {"bill", "bɪl"}, {"electricity", "ɪlɛkʈrɪsɪʈiː"},
        {"shadow", "ʃæɖoː"}, {"survey", "sərʋeː"}, {"load", "loːɖ"}, {"mounting", "maʊnt̪ɪŋ"}, {"leakage", "liːkɛd͡ʒ"},
        {"rera", "reːrɑː"}, {"office", "ɔfɪs"}, {"offices", "ɔfɪsɪz"}, {"showroom", "ʃoːruːm"}, {"retail", "riːʈeːl"},
        {"lease", "liːz"}, {"rent", "rɛnt̪"}, {"sqft", "skʋɛər fʊʈ"}, {"sq", "skʋɛər"}, {"ft", "fʊʈ"},
        {"brokerage", "broːkərɛd͡ʒ"}, {"broker", "broːkər"}, {"noc", "ɛn oː siː"}, {"fire", "faɪər"}, {"parking", "pɑːrkɪŋ"},
        {"power", "paʊər"}, {"lockin", "lɔkɪn"}, {"fitout", "fɪʈaʊʈ"}, {"floor", "floːr"}, {"pin", "pɪn"},
        {"location", "loːkeːʃən"}, {"site", "saɪʈ"}, {"visit", "ʋɪzɪʈ"}, {"property", "prɔpərʈiː"}, {"title", "ʈaɪʈəl"},
        {"titles", "ʈaɪʈəlz"}, {"registry", "rɛd͡ʒɪst̪riː"}, {"yield", "jiːlɖ"}, {"highway", "ɦaɪʋeː"}, {"truck", "ʈrək"},
        {"coaching", "koːtʃɪŋ"}, {"institute", "ɪnst̪ɪʈjuːʈ"}, {"student", "st̪juːɖənt̪"}, {"students", "st̪juːɖənt̪s"},
        {"batch", "bætʃ"}, {"batches", "bætʃɪz"}, {"faculty", "fækəlʈiː"}, {"omr", "oː ɛm ɑːr"}, {"cbt", "siː biː ʈiː"},
        {"drm", "ɖiː ɑːr ɛm"}, {"piracy", "paɪrəsiː"}, {"lecture", "lɛktʃər"}, {"lectures", "lɛktʃərz"},
        {"recorded", "rɪkɔːrɖɛɖ"}, {"live", "laɪʋ"}, {"hybrid", "ɦaɪbrɪɖ"}, {"jee", "d͡ʒiː iː iː"}, {"neet", "niːʈ"},
        {"upsc", "juː piː ɛs siː"}, {"cat", "kæʈ"}, {"ssc", "ɛs ɛs siː"}, {"exam", "ɛɡzæm"}, {"exams", "ɛɡzæmz"},
        {"result", "rɪzəlʈ"}, {"results", "rɪzəlʈs"}, {"inquiry", "ɪŋkʋaɪriː"}, {"admission", "æɖmɪʃən"},
        {"parent", "pɛrənt̪"}, {"parents", "pɛrənt̪s"}, {"attendance", "əʈɛnɖəns"}, {"defaulter", "ɖɪfɔːlʈər"},
        {"cctv", "siː siː ʈiː ʋiː"}, {"camera", "kæmrɑː"}, {"cameras", "kæmrɑːz"}, {"cam", "kæm"}, {"ip", "aɪ piː"},
        {"nvr", "ɛn ʋiː ɑːr"}, {"dvr", "ɖiː ʋiː ɑːr"}, {"tb", "ʈiː biː"}, {"gb", "d͡ʒiː biː"}, {"mb", "ɛm biː"},
        {"hd", "ɛtʃ ɖiː"}, {"4k", "foːr keː"}, {"night", "naɪʈ"}, {"vision", "ʋɪʒən"}, {"retention", "rɪʈɛnʃən"},
        {"hard", "ɦɑːrɖ"}, {"disk", "ɖɪsk"}, {"fault", "fɔːlʈ"}, {"biometric", "baɪoːmɛʈrɪk"}, {"face", "feːs"},
        {"fingerprint", "fɪŋɡərprɪnt̪"}, {"payroll", "peːroːl"}, {"boq", "biː oː kjuː"},
        {"blindspot", "blaɪnɖspɔʈ"}, {"blind", "blaɪnɖ"}, {"spot", "spɔʈ"}, {"clip", "klɪp"}, {"analog", "ænəlɔɡ"},
        {"hikvision", "ɦɪkʋɪʒən"}, {"security", "sɪkjʊrɪʈiː"}, {"surveillance", "sərʋeːləns"}, {"guard", "ɡɑːrɖ"},
        {"medflow", "mɛɖfloː"}, {"suryagrid", "suːrjəɡrɪɖ"}, {"propedge", "prɔpɛd͡ʒ"}, {"gyansetu", "ɡjɑːnsɛt̪uː"},
        {"dentadesk", "ɖɛnt̪ɑːɖɛsk"}, {"kavacheye", "kəʋətʃaɪ"}, {"edutech", "ɛɖjʊʈɛk"}, {"india", "ɪnɖɪjɑː"},
        {"indian", "ɪnɖɪjən"}, {"new", "njuː"}, {"old", "oːlɖ"}, {"best", "bɛst̪"}, {"fast", "fɑːst̪"},
        {"smart", "smɑːrʈ"}, {"quick", "kʋɪk"}, {"instant", "ɪnst̪ənt̪"}, {"full", "fʊl"}, {"direct", "ɖaɪrɛkʈ"},
        {"hidden", "ɦɪɖən"}, {"extra", "ɛkst̪rɑː"}, {"minimum", "mɪnɪməm"}, {"unlimited", "ənlɪmɪʈɛɖ"},
        {"anytime", "ɛnɪʈaɪm"}, {"check", "tʃɛk"}, {"checked", "tʃɛkɖ"}, {"checking", "tʃɛkɪŋ"}, {"send", "sɛnɖ"},
        {"sent", "sɛnt̪"}, {"share", "ʃɛər"}, {"shared", "ʃɛərɖ"}, {"show", "ʃoː"}, {"start", "st̪ɑːrʈ"},
        {"started", "st̪ɑːrʈɛɖ"}, {"starting", "st̪ɑːrʈɪŋ"}, {"stop", "st̪ɔp"}, {"close", "kloːz"}, {"closed", "kloːzɖ"},
        {"open", "oːpən"}, {"save", "seːʋ"}, {"saved", "seːʋɖ"}, {"manage", "mænɛd͡ʒ"}, {"management", "mænɛd͡ʒmənt̪"},
        {"order", "ɔːrɖər"}, {"orders", "ɔːrɖərz"}, {"delivery", "ɖɪlɪʋriː"}, {"dispatch", "ɖɪspætʃ"},
        {"update", "əpɖeːʈ"}, {"updated", "əpɖeːʈɛɖ"}, {"verify", "ʋɛrɪfaɪ"}, {"verified", "ʋɛrɪfaɪɖ"},
        {"paper", "peːpər"}, {"paperwork", "peːpərʋərk"}, {"file", "faɪl"}, {"files", "faɪlz"}, {"form", "fɔːrm"},
        {"forms", "fɔːrmz"}, {"photo", "foːʈoː"}, {"photos", "foːʈoːz"}, {"chart", "tʃɑːrʈ"}, {"cards", "kɑːrɖz"},
        {"card", "kɑːrɖ"}, {"template", "ʈɛmpleːʈ"}, {"templates", "ʈɛmpleːʈs"}, {"message", "mɛsɛd͡ʒ"},
        {"messages", "mɛsɛd͡ʒɪz"}, {"notification", "noːʈɪfɪkeːʃən"}, {"list", "lɪst̪"}, {"group", "ɡruːp"},
        {"multi", "məlʈiː"}, {"city", "sɪʈiː"}, {"town", "ʈaʊn"}, {"market", "mɑːrkɛʈ"}, {"road", "roːɖ"},
        {"main", "meːn"}, {"local", "loːkəl"}, {"area", "ɛrɪjɑː"}, {"space", "speːs"}, {"spaces", "speːsɪz"},
        {"room", "ruːm"}, {"shop", "ʃɔp"}, {"store", "st̪oːr"}, {"school", "skuːl"}, {"college", "kɔlɛd͡ʒ"},
        {"and", "ænɖ"}, {"or", "ɔːr"}, {"for", "fɔːr"}, {"with", "ʋɪt̪ʰ"}, {"from", "frɔm"}, {"to", "ʈuː"},
        {"in", "ɪn"}, {"on", "ɔn"}, {"at", "æʈ"}, {"by", "baɪ"}, {"of", "ɔf"}, {"the", "d̪ə"}, {"is", "ɪz"}, {"are", "ɑːr"},
        {"will", "ʋɪl"}, {"can", "kæn"}, {"have", "ɦæʋ"}, {"has", "ɦæz"}, {"get", "ɡɛʈ"}, {"give", "ɡɪʋ"},
        {"need", "niːɖ"}, {"want", "ʋɔnt̪"}, {"help", "ɦɛlp"}, {"work", "ʋərk"}, {"works", "ʋərks"}, {"working", "ʋərkɪŋ"},
        {"time", "ʈaɪm"}, {"now", "naʊ"}, {"later", "leːʈər"}, {"already", "ɔːlrɛɖiː"},
        {"problem", "prɔbləm"}, {"issue", "ɪʃuː"}, {"issues", "ɪʃuːz"}, {"solution", "səljuːʃən"}, {"feature", "fiːtʃər"},
        {"features", "fiːtʃərz"}, {"benefit", "bɛnɪfɪʈ"}, {"benefits", "bɛnɪfɪʈs"}, {"quality", "kʋɔlɪʈiː"},
        {"speed", "spiːɖ"}, {"safe", "seːf"}, {"secure", "sɪkjʊr"}, {"privacy", "praɪʋəsiː"},
        {"login", "lɔɡɪn"}, {"password", "pɑːsʋərɖ"}, {"phone", "foːn"}, {"sim", "sɪm"},
        {"network", "nɛʈʋərk"}, {"internet", "ɪnt̪ərnɛʈ"}, {"wifi", "ʋaɪfaɪ"}, {"server", "sərʋər"},
        {"device", "ɖɪʋaɪs"}, {"hardware", "ɦɑːrɖʋɛər"}, {"cable", "keːbəl"}, {"wire", "ʋaɪər"},
        {"screen", "skriːn"}, {"monitor", "mɔnɪʈər"}, {"printer", "prɪnt̪ər"}, {"scanner", "skænər"}, {"print", "prɪnt̪"},
        {"digital", "ɖɪd͡ʒɪʈəl"}, {"alerting", "ələrt̪ɪŋ"}, {"monitoring", "mɔnɪʈərɪŋ"}, {"maintenance", "meːnt̪ɛnəns"},
        {"repair", "rɪpɛər"}, {"replace", "rɪpleːs"}, {"replacement", "rɪpleːsmənt̪"}, {"complaint", "kəmpleːnt̪"},
        {"feedback", "fiːɖbæk"}, {"review", "rɪʋjuː"}, {"rating", "reːʈɪŋ"}, {"brand", "brænɖ"}, {"branded", "brænɖɛɖ"},
        {"whitelabel", "ʋɑɪʈleːbəl"}, {"margin", "mɑːrd͡ʒɪn"}, {"revenue", "rɛʋɛnjuː"}, {"sales", "seːlz"},
        {"lead", "liːɖ"}, {"leads", "liːɖz"}, {"conversion", "kənʋərʒən"}, {"pipeline", "paɪplaɪn"},
        {"followup", "fɔloːəp"}, {"meeting", "miːʈɪŋ"}, {"presentation", "prɛzənt̪eːʃən"}, {"proposal", "prəpoːzəl"},
        {"contract", "kɔnt̪rækʈ"}, {"agreement", "əɡriːmənt̪"}, {"terms", "ʈərmz"}, {"policy", "pɔlɪsiː"},
        {"license", "laɪsəns"}, {"subscription", "səbskrɪpʃən"}, {"renewal", "rɪnjuːəl"}, {"renew", "rɪnjuː"},
        {"expire", "ɛkspaɪər"}, {"expiry", "ɛkspaɪriː"}, {"validity", "ʋælɪɖɪʈiː"}, {"active", "ækʈɪʋ"},
        {"pending", "pɛnɖɪŋ"}, {"approved", "əpruːʋɖ"}, {"approval", "əpruːʋəl"}, {"process", "prɔsɛs"},
        {"step", "st̪ɛp"}, {"steps", "st̪ɛps"}, {"simple", "sɪmpəl"}, {"clear", "klɪər"}, {"exact", "ɛɡzækʈ"},
        {"total", "ʈoːʈəl"}, {"average", "æʋrɛd͡ʒ"}, {"daily", "ɖeːliː"}, {"weekly", "ʋiːkliː"},
        {"yearly", "jɪərliː"}, {"quarterly", "kʋɔːrʈərliː"}, {"shift", "ʃɪfʈ"}, {"staffing", "st̪ɑːfɪŋ"},
        {"training", "ʈreːnɪŋ"}, {"onboarding", "ɔnboːrɖɪŋ"}, {"session", "sɛʃən"}, {"zoom", "zuːm"},
        {"google", "ɡuːɡəl"}, {"meet", "miːʈ"}, {"calendar", "kælɛnɖər"}, {"date", "ɖeːʈ"},
        {"confirming", "kənfərmɪŋ"}, {"connect", "kənɛkʈ"}, {"connected", "kənɛkʈɛɖ"}, {"connection", "kənɛkʃən"},
        {"available", "əʋeːləbəl"}, {"unavailable", "ənəʋeːləbəl"}, {"urgent", "ərd͡ʒənt̪"}, {"priority", "praɪɔrɪʈiː"},
        {"standard", "st̪ænɖərɖ"}, {"premium", "priːmɪjəm"}, {"value", "ʋæljuː"}, {"money", "məniː"},
        {"cash", "kæʃ"}, {"upi", "juː piː aɪ"}, {"credit", "krɛɖɪʈ"}, {"debit", "ɖɛbɪʈ"}, {"wallet", "ʋɔlɛʈ"},
        {"receipt", "rɪsiːʈ"}, {"ledger", "lɛd͡ʒər"}, {"stock", "st̪ɔk"}, {"inventory", "ɪnʋɛnt̪ɔriː"},
        {"purchase", "pərtʃɛs"}, {"supplier", "səplaɪər"}, {"product", "prɔɖəkʈ"}, {"products", "prɔɖəkʈs"},
        {"model", "mɔɖəl"}, {"models", "mɔɖəlz"}, {"version", "ʋərʒən"}, {"module", "mɔɖjuːl"},
        {"sensor", "sɛnsər"}, {"battery", "bæʈriː"}, {"roof", "ruːf"}, {"meter", "miːʈər"},
        {"grid", "ɡrɪɖ"}, {"watt", "ʋɔʈ"}, {"kilowatt", "kɪloːʋɔʈ"}, {"voltage", "ʋoːlʈɛd͡ʒ"},
        {"angle", "æŋɡəl"}, {"building", "bɪlɖɪŋ"}, {"campus", "kæmpəs"}, {"hostel", "ɦɔst̪əl"},
        {"classroom", "klɑːsruːm"}, {"teacher", "ʈiːtʃər"}, {"teachers", "ʈiːtʃərz"}, {"syllabus", "sɪləbəs"},
        {"notes", "noːʈs"}, {"quiz", "kʋɪz"}, {"score", "skoːr"}, {"rank", "ræŋk"}, {"merit", "mɛrɪʈ"},
        {"certificate", "sərʈɪfɪkɛʈ"}, {"badge", "bæd͡ʒ"}, {"id", "aɪ ɖiː"}, {"code", "koːɖ"},
    };
    return m;
}

std::vector<std::string> digits_to_english_words(const std::string& num_str) {
    static const char* kSmall[] = {
        "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
        "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen",
        "eighteen", "nineteen",
    };
    static const char* kTens[] = {
        "", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety",
    };

    std::string clean;
    for (char c : num_str) {
        if (c != ',') clean.push_back(c);
    }
    bool all_digits = !clean.empty();
    for (char c : clean) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            all_digits = false;
            break;
        }
    }
    if (all_digits && clean.size() <= 4) {
        int val = std::atoi(clean.c_str());
        if (val < 20) return {kSmall[val]};
        if (val < 100) {
            std::vector<std::string> w = {kTens[val / 10]};
            if (val % 10 != 0) w.push_back(kSmall[val % 10]);
            return w;
        }
        std::vector<std::string> w;
        if (val >= 1000) {
            auto sub = digits_to_english_words(std::to_string(val / 1000));
            w.insert(w.end(), sub.begin(), sub.end());
            w.push_back("thousand");
            val %= 1000;
        }
        if (val >= 100) {
            w.push_back(kSmall[val / 100]);
            w.push_back("hundred");
            val %= 100;
        }
        if (val > 0) {
            auto sub = digits_to_english_words(std::to_string(val));
            w.insert(w.end(), sub.begin(), sub.end());
        }
        return w;
    }

    std::vector<std::string> out;
    for (char c : clean) {
        if (c >= '0' && c <= '9') out.push_back(kSmall[c - '0']);
        else if (c == '.') out.push_back("point");
    }
    return out;
}

}  // namespace

const std::vector<std::string>& ipa_symbols() {
    return get_symbols_vec();
}

int32_t ipa_symbol_to_id(const std::string& sym) noexcept {
    const auto& m = get_sym_map();
    auto it = m.find(sym);
    return (it == m.end()) ? -1 : it->second;
}

std::string pre_g2p_normalize(const std::string& raw_text_utf8) {
    // Strip control tags like [TONE: ...] [ACTION: ...] if still present, normalize ITN, clean spaces.
    std::string stripped;
    stripped.reserve(raw_text_utf8.size());
    bool in_bracket = false;
    for (char c : raw_text_utf8) {
        if (c == '[') {
            in_bracket = true;
            continue;
        }
        if (c == ']') {
            in_bracket = false;
            continue;
        }
        if (!in_bracket) stripped.push_back(c);
    }
    return normalize_itn(stripped);
}

std::string devanagari_word_to_ipa(const std::string& word_utf8) {
    const auto cps = split_utf8(word_utf8);
    std::vector<std::string> chars;
    const auto& nmerge = nukta_merge();
    for (size_t i = 0; i < cps.size(); ++i) {
        if (i + 1 < cps.size() && cps[i + 1].bytes == "़") {
            auto it = nmerge.find(cps[i].bytes);
            if (it != nmerge.end()) {
                chars.push_back(it->second);
                ++i;
                continue;
            }
        }
        chars.push_back(cps[i].bytes);
    }

    struct Unit {
        enum Kind { V, CV, C_HAL, C_SCHWA, N } kind;
        std::string core;
        bool has_explicit_vowel = false;
    };

    const auto& vowels = deva_vowels();
    const auto& matras = deva_matras();
    const auto& cons = deva_consonants();
    const auto& nas = nasal_assim();

    std::vector<Unit> units;
    const size_t n = chars.size();
    for (size_t i = 0; i < n;) {
        const std::string& ch = chars[i];
        if (auto it = vowels.find(ch); it != vowels.end()) {
            units.push_back({Unit::V, it->second, true});
            ++i;
            continue;
        }
        if (auto it = cons.find(ch); it != cons.end()) {
            if (i + 1 < n && chars[i + 1] == "्") {
                units.push_back({Unit::C_HAL, it->second, false});
                i += 2;
                continue;
            }
            if (i + 1 < n) {
                if (auto mit = matras.find(chars[i + 1]); mit != matras.end()) {
                    units.push_back({Unit::CV, it->second + mit->second, true});
                    i += 2;
                    continue;
                }
            }
            units.push_back({Unit::C_SCHWA, it->second, false});
            ++i;
            continue;
        }
        if (ch == "ं") {
            const std::string nxt = (i + 1 < n) ? chars[i + 1] : "";
            auto nit = nas.find(nxt);
            units.push_back({Unit::N, (nit != nas.end()) ? nit->second : "̃", true});
            ++i;
            continue;
        }
        if (ch == "ँ") {
            units.push_back({Unit::N, "̃", true});
            ++i;
            continue;
        }
        if (ch == "ः") {
            units.push_back({Unit::N, "ɦ", true});
            ++i;
            continue;
        }
        ++i;
    }

    const size_t prefix_block_idx = detect_morph_prefix_unit_boundary(chars);
    std::string out;
    const size_t u_len = units.size();
    for (size_t idx = 0; idx < u_len; ++idx) {
        const auto& u = units[idx];
        if (u.kind != Unit::C_SCHWA) {
            out += u.core;
            continue;
        }
        // Word-final schwa deletion (except single-unit word or after halant cluster).
        if (idx + 1 == u_len) {
            const bool prev_is_hal = (idx > 0 && units[idx - 1].kind == Unit::C_HAL);
            if (u_len > 1 && !prev_is_hal) out += u.core;
            else out += u.core + "ə";
            continue;
        }
        // Morphological prefix boundary blocks schwa deletion on root onset syllable.
        if (idx == prefix_block_idx) {
            out += u.core + "ə";
            continue;
        }
        // Choudhury & Basu medial schwa deletion in V C_SCHWA C V.
        const bool prev_has_vowel = (idx > 0 && units[idx - 1].has_explicit_vowel);
        const bool nxt_cv = (idx + 1 < u_len && (units[idx + 1].kind == Unit::CV || units[idx + 1].kind == Unit::V));
        const bool prev_not_hal = !(idx > 0 && units[idx - 1].kind == Unit::C_HAL);
        if (prev_has_vowel && prev_not_hal && nxt_cv) {
            out += u.core;
        } else {
            out += u.core + "ə";
        }
    }
    return out;
}

std::string indian_english_word_to_ipa(const std::string& word_ascii) {
    std::string w;
    w.reserve(word_ascii.size());
    for (unsigned char c : word_ascii) {
        w.push_back(static_cast<char>(std::tolower(c)));
    }
    const auto& lex = indian_b2b_lexicon();
    if (auto it = lex.find(w); it != lex.end()) {
        return it->second;
    }

    static const std::pair<const char*, const char*> kRules[] = {
        {"tion", "ʃən"}, {"sion", "ʒən"}, {"ch", "tʃ"}, {"sh", "ʃ"}, {"th", "t̪ʰ"},
        {"ph", "f"}, {"ng", "ŋ"}, {"ee", "iː"}, {"oo", "uː"}, {"ai", "eː"}, {"ay", "eː"},
        {"oa", "oː"}, {"ou", "aʊ"}, {"ow", "aʊ"}, {"qu", "kʋ"}, {"ck", "k"},
    };
    static const std::unordered_map<char, const char*> kCharMap = {
        {'a', "ə"}, {'b', "b"}, {'c', "k"}, {'d', "ɖ"}, {'e', "ɛ"}, {'f', "f"}, {'g', "ɡ"}, {'h', "ɦ"},
        {'i', "ɪ"}, {'j', "d͡ʒ"}, {'k', "k"}, {'l', "l"}, {'m', "m"}, {'n', "n"}, {'o', "oː"}, {'p', "p"},
        {'q', "k"}, {'r', "r"}, {'s', "s"}, {'t', "ʈ"}, {'u', "ʊ"}, {'v', "ʋ"}, {'w', "ʋ"}, {'x', "ks"},
        {'y', "j"}, {'z', "z"},
    };

    std::string out;
    for (size_t i = 0; i < w.size();) {
        bool matched = false;
        for (const auto& [pat, rep] : kRules) {
            const size_t plen = std::char_traits<char>::length(pat);
            if (w.compare(i, plen, pat) == 0) {
                out += rep;
                i += plen;
                matched = true;
                break;
            }
        }
        if (!matched) {
            if (auto it = kCharMap.find(w[i]); it != kCharMap.end()) out += it->second;
            ++i;
        }
    }
    return out;
}

std::string text_to_ipa(const std::string& text_utf8, bool run_pre_normalizer) {
    const std::string norm = run_pre_normalizer ? pre_g2p_normalize(text_utf8) : text_utf8;
    const auto cps = split_utf8(norm);

    std::vector<std::string> parts;
    for (size_t i = 0; i < cps.size();) {
        const uint32_t cp = cps[i].cp;
        if (is_devanagari(cp)) {
            if (cps[i].bytes == "।") {
                parts.push_back(".");
                ++i;
                continue;
            }
            std::string word;
            while (i < cps.size() && is_devanagari(cps[i].cp) && cps[i].bytes != "।") {
                word += cps[i].bytes;
                ++i;
            }
            const std::string ipa = devanagari_word_to_ipa(word);
            if (!ipa.empty()) parts.push_back(ipa);
            continue;
        }
        if (cp < 128 && std::isalpha(static_cast<unsigned char>(cp))) {
            std::string word;
            while (i < cps.size() && cps[i].cp < 128 &&
                   (std::isalpha(static_cast<unsigned char>(cps[i].cp)) || cps[i].cp == '\'')) {
                word.push_back(static_cast<char>(cps[i].cp));
                ++i;
            }
            const std::string ipa = indian_english_word_to_ipa(word);
            if (!ipa.empty()) parts.push_back(ipa);
            continue;
        }
        if (cp < 128 && std::isdigit(static_cast<unsigned char>(cp))) {
            std::string num;
            while (i < cps.size() && cps[i].cp < 128 &&
                   (std::isdigit(static_cast<unsigned char>(cps[i].cp)) || cps[i].cp == ',' || cps[i].cp == '.')) {
                num.push_back(static_cast<char>(cps[i].cp));
                ++i;
            }
            const auto words = digits_to_english_words(num);
            std::string joined;
            for (size_t wi = 0; wi < words.size(); ++wi) {
                if (wi > 0) joined.push_back(' ');
                joined += indian_english_word_to_ipa(words[wi]);
            }
            if (!joined.empty()) parts.push_back(joined);
            continue;
        }
        if (cps[i].bytes == "%") {
            parts.push_back("pərsɛnt̪");
        } else if (cps[i].bytes == "₹") {
            parts.push_back("ruːpiːz");
        } else if (cps[i].bytes == "." || cps[i].bytes == "," || cps[i].bytes == "!" || cps[i].bytes == "?") {
            parts.push_back(cps[i].bytes);
        }
        ++i;
    }

    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) joined.push_back(' ');
        joined += parts[i];
    }
    return joined;
}

std::vector<int32_t> encode_ipa_ids(const std::string& text_utf8, bool run_pre_normalizer) {
    const std::string ipa = text_to_ipa(text_utf8, run_pre_normalizer);
    const auto cps = split_utf8(ipa);
    std::vector<int32_t> ids;
    ids.reserve(cps.size() + 2);
    ids.push_back(1);  // <bos>
    for (const auto& c : cps) {
        const int32_t id = ipa_symbol_to_id(c.bytes);
        if (id >= 0) ids.push_back(id);
    }
    ids.push_back(2);  // <eos>
    return ids;
}

}  // namespace ubvy
