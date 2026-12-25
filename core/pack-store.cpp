// Implementation of the GUI-independent voice-pack store (see
// pack-store.hpp). Validation/storage rules mirror the historical Qt
// store (the former Qt store) exactly; every frontend now
// delegates here.
#include "pack-store.hpp"
#include "pack-ids.hpp"
#include "voice-bank.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX  // keep std::min/std::max usable after <windows.h>
#endif
#include <windows.h>
#endif

namespace voracle::core {
namespace {

namespace fs = std::filesystem;

// ---------------------------------------------------------------- SHA-256
struct Sha256 {
    std::uint32_t h[8]{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::uint64_t total = 0;
    unsigned char buf[64]{};
    std::size_t buflen = 0;
    static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const unsigned char *p) {
        static const std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(p[i * 4]) << 24) | (std::uint32_t(p[i * 4 + 1]) << 16) |
                   (std::uint32_t(p[i * 4 + 2]) << 8) | std::uint32_t(p[i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        auto [a, b, c, d, e, f, g, hh] = std::tuple{h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]};
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const unsigned char *p, std::size_t n) {
        total += n;
        while (n) {
            const std::size_t take = std::min(n, sizeof(buf) - buflen);
            std::memcpy(buf + buflen, p, take);
            buflen += take; p += take; n -= take;
            if (buflen == sizeof(buf)) { block(buf); buflen = 0; }
        }
    }
    std::string hexDigest() {
        const std::uint64_t bits = total * 8;
        const unsigned char pad = 0x80;
        update(&pad, 1);
        const unsigned char zero = 0;
        while (buflen != 56) update(&zero, 1);
        unsigned char lenb[8];
        for (int i = 0; i < 8; ++i) lenb[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        // Feed length without disturbing total (block processes directly).
        std::memcpy(buf + buflen, lenb, 8);
        block(buf);
        static const char *digits = "0123456789abcdef";
        std::string out;
        for (int i = 0; i < 8; ++i)
            for (int s = 28; s >= 0; s -= 4) out += digits[(h[i] >> s) & 0xF];
        return out;
    }
};

// ------------------------------------------------------------------- JSON
struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string str;
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;
    const Json *find(const std::string &key) const {
        if (type != Type::Object) return nullptr;
        for (const auto &kv : object)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string &text) : text_(text) {}
    bool parse(Json &out) {
        pos_ = 0;
        if (!value(out)) return false;
        skipWs();
        return pos_ == text_.size();
    }

private:
    const std::string &text_;
    std::size_t pos_ = 0;
    void skipWs() {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                                       text_[pos_] == '\n' || text_[pos_] == '\r'))
            ++pos_;
    }
    static void appendUtf8(std::string &out, unsigned long cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned &cp) {
        if (pos_ + 4 > text_.size()) return false;
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_++];
            cp *= 16;
            if (c >= '0' && c <= '9') cp += unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') cp += unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') cp += unsigned(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string &out) {
        if (pos_ >= text_.size() || text_[pos_] != '"') return false;
        ++pos_;
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') return true;
            if (c != '\\') {
                if (static_cast<unsigned char>(c) < 0x20) return false;
                out += c;
                continue;
            }
            if (pos_ >= text_.size()) return false;
            const char e = text_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 <= text_.size() && text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            unsigned lo = 0;
                            if (!hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else return false;
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
                    appendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(Json &out) {
        skipWs();
        if (pos_ >= text_.size()) return false;
        const char c = text_[pos_];
        if (c == '{') {
            ++pos_;
            out.type = Json::Type::Object;
            skipWs();
            if (pos_ < text_.size() && text_[pos_] == '}') { ++pos_; return true; }
            for (;;) {
                skipWs();
                std::string key;
                if (!string(key)) return false;
                skipWs();
                if (pos_ >= text_.size() || text_[pos_] != ':') return false;
                ++pos_;
                Json v;
                if (!value(v)) return false;
                out.object.push_back({key, std::move(v)});
                skipWs();
                if (pos_ < text_.size() && text_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < text_.size() && text_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
        }
        if (c == '[') {
            ++pos_;
            out.type = Json::Type::Array;
            skipWs();
            if (pos_ < text_.size() && text_[pos_] == ']') { ++pos_; return true; }
            for (;;) {
                Json v;
                if (!value(v)) return false;
                out.array.push_back(std::move(v));
                skipWs();
                if (pos_ < text_.size() && text_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < text_.size() && text_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
        }
        if (c == '"') {
            out.type = Json::Type::String;
            return string(out.str);
        }
        if (text_.compare(pos_, 4, "true") == 0) { pos_ += 4; out.type = Json::Type::Bool; out.boolean = true; return true; }
        if (text_.compare(pos_, 5, "false") == 0) { pos_ += 5; out.type = Json::Type::Bool; out.boolean = false; return true; }
        if (text_.compare(pos_, 4, "null") == 0) { pos_ += 4; out.type = Json::Type::Null; return true; }
        // Locale-independent number grammar (JSON: -?(0|[1-9]\d*)(\.\d+)?
        // ([eE][+-]?\d+)?). std::strtod is locale-sensitive: in fr_FR it
        // consumes the ',' after "1" as a decimal separator and breaks
        // the object parse (catalogs failed to load for fribidi users).
        {
            std::size_t p = pos_;
            bool neg = false;
            if (p < text_.size() && text_[p] == '-') { neg = true; ++p; }
            if (p >= text_.size() || text_[p] < '0' || text_[p] > '9') return false;
            double value = 0;
            if (text_[p] == '0') {
                ++p;
            } else {
                while (p < text_.size() && text_[p] >= '0' && text_[p] <= '9') {
                    value = value * 10 + double(text_[p] - '0');
                    ++p;
                }
            }
            if (p < text_.size() && text_[p] == '.') {
                ++p;
                if (p >= text_.size() || text_[p] < '0' || text_[p] > '9') return false;
                double scale = 0.1;
                while (p < text_.size() && text_[p] >= '0' && text_[p] <= '9') {
                    value += double(text_[p] - '0') * scale;
                    scale *= 0.1;
                    ++p;
                }
            }
            if (p < text_.size() && (text_[p] == 'e' || text_[p] == 'E')) {
                ++p;
                bool eneg = false;
                if (p < text_.size() && (text_[p] == '+' || text_[p] == '-')) {
                    eneg = text_[p] == '-';
                    ++p;
                }
                if (p >= text_.size() || text_[p] < '0' || text_[p] > '9') return false;
                int e = 0;
                while (p < text_.size() && text_[p] >= '0' && text_[p] <= '9') {
                    e = e * 10 + (text_[p] - '0');
                    ++p;
                }
                value *= std::pow(10.0, eneg ? -e : e);
            }
            pos_ = p;
            out.type = Json::Type::Number;
            out.number = neg ? -value : value;
            return true;
        }
    }
};

bool parseJson(const std::string &text, Json &out) { return JsonParser(text).parse(out); }

std::string jsonEscape(const std::string &s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof(b), "\\u%04x", c);
                    out += b;
                } else out += c;
        }
    }
    return out + "\"";
}

// --------------------------------------------------------------- helpers
bool jsonInt(const Json *v, int &out) {
    if (!v || v->type != Json::Type::Number) return false;
    const double d = v->number;
    if (!std::isfinite(d) || d != std::trunc(d) || d < -2147483648.0 || d > 2147483647.0)
        return false;
    out = int(d);
    return true;
}

std::string trimAscii(const std::string &s) {
    std::size_t b = 0, e = s.size();
    auto sp = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (b < e && sp(s[b])) ++b;
    while (e > b && sp(s[e - 1])) --e;
    return s.substr(b, e - b);
}

struct PackMeta {
    std::string packId, name, version;
};

class Fail {
public:
    explicit Fail(PackStore::Translator tr) : tr_(std::move(tr)) {}
    void require(bool cond, const char *message) const {
        if (!cond) throw std::runtime_error(tr_ ? tr_(message) : std::string(message));
    }

private:
    PackStore::Translator tr_;
};

std::string cleanText(const Json *v, const Fail &fail, const char *message, std::size_t maxLength) {
    fail.require(v && v->type == Json::Type::String, message);
    const std::string &s = v->str;
    fail.require(!trimAscii(s).empty() && s.size() <= maxLength, message);
    for (unsigned char c : s) fail.require(c >= 32, message);
    return s;
}

bool validVersion(const std::string &v) {
    int parts = 0;
    std::size_t i = 0;
    while (i < v.size()) {
        std::size_t j = v.find('.', i);
        if (j == std::string::npos) j = v.size();
        if (j == i) return false;
        for (std::size_t k = i; k < j; ++k)
            if (v[k] < '0' || v[k] > '9') return false;
        ++parts;
        i = j + 1;
    }
    return parts == 3 && !v.empty() && v.back() != '.';
}

PackMeta parsePackJson(const std::string &bytes, const Fail &fail) {
    Json doc;
    fail.require(parseJson(bytes, doc) && doc.type == Json::Type::Object, "Invalid pack.json");
    int schema = 0;
    fail.require(jsonInt(doc.find("schema_version"), schema) && schema == 1, "Invalid pack schema");
    PackMeta meta;
    const Json *id = doc.find("pack_id");
    meta.packId = (id && id->type == Json::Type::String) ? id->str : "";
    fail.require(isValidPackId(meta.packId), "Invalid pack ID");
    meta.name = cleanText(doc.find("pack_name"), fail, "Invalid pack name", 128);
    const Json *ver = doc.find("version");
    meta.version = (ver && ver->type == Json::Type::String) ? ver->str : "";
    fail.require(validVersion(meta.version), "Invalid version");
    return meta;
}

std::string parseCatalog(const std::string &bytes, std::vector<PackVoice> &voices, const Fail &fail) {
    Json doc;
    fail.require(parseJson(bytes, doc) && doc.type == Json::Type::Object, "Invalid voice catalog");
    int schema = 0;
    fail.require(jsonInt(doc.find("schema_version"), schema) && schema == 1, "Invalid voice catalog");
    const Json *arr = doc.find("voices");
    fail.require(arr && arr->type == Json::Type::Array && !arr->array.empty(), "Invalid voice catalog");
    voices.clear();
    std::set<std::string> ids;
    std::vector<int> speakers;
    for (const auto &entry : arr->array) {
        fail.require(entry.type == Json::Type::Object, "Invalid voice catalog");
        PackVoice voice;
        const Json *id = entry.find("id");
        voice.id = (id && id->type == Json::Type::String) ? id->str : "";
        fail.require(isValidVoiceId(voice.id), "Invalid voice ID");
        fail.require(!ids.count(voice.id), "Duplicate voice ID");
        ids.insert(voice.id);
        voice.label = cleanText(entry.find("label"), fail, "Invalid voice label", 256);
        fail.require(jsonInt(entry.find("speaker"), voice.speaker), "Invalid speaker index");
        fail.require(jsonInt(entry.find("pitch"), voice.pitch), "Invalid pitch");
        fail.require(voice.pitch >= -12 && voice.pitch <= 12, "Invalid pitch");
        speakers.push_back(voice.speaker);
        voices.push_back(voice);
    }
    std::set<int> got(speakers.begin(), speakers.end()), expected;
    for (int i = 0; i < int(voices.size()); ++i) expected.insert(i);
    fail.require(got == expected, "Speaker indices must be contiguous");
    const Json *def = doc.find("default_voice");
    const std::string defaultVoice = (def && def->type == Json::Type::String) ? def->str : "";
    fail.require(ids.count(defaultVoice), "Invalid default voice");
    return defaultVoice;
}

std::map<std::string, std::int64_t> expectedModels(const std::set<std::string> &files,
                                                   std::size_t voiceCount, const Fail &fail) {
    std::map<std::string, std::int64_t> sizes{{"phone.weights", 14541440},
                                              {"pitch.weights", 7019116}};
    if (files.count("vocoder-shared-v1.weights")) {
        sizes["vocoder-shared-v1.weights"] = 17465356;
        for (std::size_t i = 0; i < voiceCount; ++i)
            sizes["speaker-" + std::to_string(i) + ".weights"] = 1573888;
    } else {
        for (std::size_t i = 0; i < voiceCount; ++i)
            sizes["vocoder-" + std::to_string(i) + ".weights"] = 17465356;
    }
    std::set<std::string> keys;
    for (const auto &kv : sizes) keys.insert(kv.first);
    fail.require(files == keys, "Unexpected or missing model files");
    return sizes;
}

int compareVersions(const std::string &a, const std::string &b) {
    auto parts = [](const std::string &v) {
        std::vector<int> out;
        std::size_t i = 0;
        while (i <= v.size()) {
            const std::size_t j = v.find('.', i);
            const std::string p = v.substr(i, j == std::string::npos ? j : j - i);
            out.push_back(p.empty() ? 0 : std::stoi(p));
            if (j == std::string::npos) break;
            i = j + 1;
        }
        while (out.size() < 3) out.push_back(0);
        return out;
    };
    const auto pa = parts(a), pb = parts(b);
    for (int i = 0; i < 3; ++i)
        if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    return 0;
}

bool isSafeEntryName(const std::string &name) {
    if (name.empty() || name[0] == '/') return false;
    if (name.find('\\') != std::string::npos || name.find(':') != std::string::npos) return false;
    for (unsigned char c : name)
        if (c < 32) return false;
    std::size_t i = 0;
    while (i <= name.size()) {
        const std::size_t j = name.find('/', i);
        const std::string seg = name.substr(i, j == std::string::npos ? j : j - i);
        if (seg == "..") return false;
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return true;
}

void validatePngIcon(const unsigned char *b, std::size_t n, const Fail &fail, const char *label) {
    fail.require(n >= 24 && n <= std::size_t(PackStore::kMaxIconBytes), label);
    static const unsigned char kSignature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    fail.require(std::memcmp(b, kSignature, 8) == 0, label);
    fail.require(std::memcmp(b + 12, "IHDR", 4) == 0, label);
    auto be32 = [](const unsigned char *p) {
        return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
               (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
    };
    const std::uint32_t width = be32(b + 16), height = be32(b + 20);
    fail.require(width >= 1 && width <= std::uint32_t(PackStore::kMaxIconDimension) &&
                     height >= 1 && height <= std::uint32_t(PackStore::kMaxIconDimension),
                 label);
}

std::string stripDotSlash(std::string name) {
    while (name.rfind("./", 0) == 0) name.erase(0, 2);
    return name;
}

bool isJunkEntry(const std::string &name) {
    return name.rfind("__MACOSX/", 0) == 0 || name == ".DS_Store" ||
           (name.size() > 10 && name.ends_with("/.DS_Store"));
}

std::uint16_t le16(const unsigned char *p) { return std::uint16_t(p[0] | (p[1] << 8)); }
std::uint32_t le32(const unsigned char *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}

struct ZipEntry {
    std::string name;
    std::uint16_t method = 0;
    std::uint32_t crc = 0;
    std::uint64_t compressedSize = 0;
    std::uint64_t size = 0;
    std::uint64_t localOffset = 0;
    bool directory = false;
};

std::vector<ZipEntry> parseZip(const unsigned char *data, std::size_t total, const Fail &fail) {
    fail.require(total >= 22, "Invalid ZIP file");
    std::size_t eocd = std::string::npos;
    // EOCD is at most 64 KiB + 22 bytes from the end. Compute the window
    // without unsigned underflow for files smaller than that (the old
    // signed expression must not be transcribed with size_t arithmetic).
    const std::size_t window = std::min<std::size_t>(total, 65536 + 22);
    const std::size_t scanStart = total - window;
    for (std::size_t i = total - 22;; --i) {
        if (le32(data + i) == 0x06054b50u) { eocd = i; break; }
        if (i == scanStart) break;
    }
    fail.require(eocd != std::string::npos, "Invalid ZIP file");
    const std::uint16_t count = le16(data + eocd + 10);
    const std::uint32_t cdSize = le32(data + eocd + 12);
    const std::uint32_t cdOffset = le32(data + eocd + 16);
    fail.require(count != 0xFFFF && cdSize != 0xFFFFFFFFu && cdOffset != 0xFFFFFFFFu,
                 "ZIP64 packs are not supported");
    fail.require(std::uint64_t(cdOffset) + cdSize <= total, "Invalid ZIP file");
    std::vector<ZipEntry> entries;
    const unsigned char *p = data + cdOffset;
    const unsigned char *cdEnd = p + cdSize;
    for (std::uint32_t i = 0; i < count; ++i) {
        fail.require(p + 46 <= cdEnd && le32(p) == 0x02014b50u, "Invalid ZIP file");
        const std::uint16_t flags = le16(p + 8);
        fail.require(!(flags & 0x1), "Encrypted ZIP entries are not supported");
        const std::uint32_t externalAttrs = le32(p + 38);
        fail.require(((externalAttrs >> 16) & 0xF000) != 0xA000, "ZIP symlink forbidden");
        ZipEntry e;
        e.method = le16(p + 10);
        e.crc = le32(p + 16);
        e.compressedSize = le32(p + 20);
        e.size = le32(p + 24);
        const std::uint16_t nameLen = le16(p + 28);
        const std::uint16_t extraLen = le16(p + 30);
        const std::uint16_t commentLen = le16(p + 32);
        e.localOffset = le32(p + 42);
        fail.require(p + 46 + nameLen + extraLen + commentLen <= cdEnd, "Invalid ZIP file");
        e.name.assign(reinterpret_cast<const char *>(p + 46), nameLen);
        // Archives created by Windows tools often use backslashes as
        // separators; normalize to '/' so entry validation (which
        // rejects backslashes as unsafe) sees the same canonical names
        // regardless of the producing tool.
        for (char &c : e.name)
            if (c == '\\') c = '/';
        e.directory = !e.name.empty() && e.name.back() == '/';
        entries.push_back(std::move(e));
        p += 46 + nameLen + extraLen + commentLen;
    }
    return entries;
}

// Stream one entry to `out` (file) or `sink` (memory), feeding SHA-256
// and CRC; written must equal the declared size. Mirrors the Qt store.
void extractEntry(const unsigned char *data, std::size_t total, const ZipEntry &e,
                  std::FILE *out, std::vector<unsigned char> *sink, Sha256 *hash,
                  const Fail &fail) {
    fail.require(e.localOffset + 30 <= total && le32(data + e.localOffset) == 0x04034b50u,
                 "Invalid ZIP file");
    const unsigned char *lp = data + e.localOffset;
    const std::uint16_t nameLen = le16(lp + 26);
    const std::uint16_t extraLen = le16(lp + 28);
    const std::uint64_t dataOffset = e.localOffset + 30 + nameLen + extraLen;
    fail.require(dataOffset + e.compressedSize <= total, "Invalid ZIP file");
    const unsigned char *src = data + dataOffset;
    uLong crc = crc32(0L, Z_NULL, 0);
    std::uint64_t written = 0;
    auto emit = [&](const unsigned char *chunk, std::size_t n) {
        if (n == 0) return;
        if (out) fail.require(std::fwrite(chunk, 1, n, out) == n, "Cannot write pack file");
        if (sink) sink->insert(sink->end(), chunk, chunk + n);
        if (hash) hash->update(chunk, n);
        crc = crc32(crc, chunk, static_cast<uInt>(n));
        written += n;
    };
    if (e.method == 0) {
        fail.require(e.compressedSize == e.size, "Invalid ZIP file");
        emit(src, std::size_t(e.compressedSize));
    } else if (e.method == 8) {
        z_stream zs{};
        zs.next_in = const_cast<Bytef *>(src);
        zs.avail_in = static_cast<uInt>(e.compressedSize);
        fail.require(inflateInit2(&zs, -MAX_WBITS) == Z_OK, "Invalid ZIP file");
        std::array<unsigned char, 64 * 1024> buf{};
        int ret = Z_OK;
        while (ret == Z_OK) {
            zs.next_out = buf.data();
            zs.avail_out = static_cast<uInt>(buf.size());
            ret = inflate(&zs, Z_NO_FLUSH);
            const std::size_t produced = buf.size() - zs.avail_out;
            if (produced) emit(buf.data(), produced);
            fail.require(written <= e.size, "Invalid ZIP entry size");
            if (ret == Z_STREAM_END) break;
            fail.require(ret == Z_OK || ret == Z_BUF_ERROR, "Invalid ZIP file");
            if (ret == Z_BUF_ERROR) break;
        }
        inflateEnd(&zs);
        fail.require(ret == Z_STREAM_END, "Invalid ZIP file");
    } else {
        fail.require(false, "Unsupported ZIP compression");
    }
    fail.require(written == e.size, "Invalid ZIP entry size");
    fail.require(std::uint32_t(crc) == e.crc, "ZIP entry CRC mismatch");
}

// Read-only mapping of the pack ZIP (mmap on POSIX; whole-file read on
// Windows where CreateFileMapping adds no benefit at pack sizes).
struct MappedFile {
    const unsigned char *data = nullptr;
    std::size_t size = 0;
#ifdef _WIN32
    std::vector<unsigned char> owned;
#else
    int fd = -1;
#endif
    ~MappedFile() {
#ifndef _WIN32
        if (data) ::munmap(const_cast<unsigned char *>(data), size);
        if (fd >= 0) ::close(fd);
#endif
    }
    bool open(const std::string &path) {
#ifdef _WIN32
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const std::streampos end = in.tellg();
        if (end < 0) return false;
        owned.resize(std::size_t(end));
        in.seekg(0);
        if (!owned.empty() && !in.read(reinterpret_cast<char *>(owned.data()),
                                       std::streamsize(owned.size())))
            return false;
        data = owned.data();
        size = owned.size();
        return true;
#else
        fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) return false;
        struct stat st{};
        if (::fstat(fd, &st) != 0 || st.st_size < 0) return false;
        size = std::size_t(st.st_size);
        if (size == 0) { data = reinterpret_cast<const unsigned char *>(""); return true; }
        void *p = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p == MAP_FAILED) return false;
        data = static_cast<const unsigned char *>(p);
        return true;
#endif
    }
};

std::string readInstalled(const std::string &path, const Fail &fail, const char *label) {
    std::error_code ec;
    const auto sz = fs::file_size(path, ec);
    fail.require(!ec, label);
    fail.require(sz <= std::uint64_t(PackStore::kMaxMetadataBytes), label);
    std::ifstream in(path, std::ios::binary);
    fail.require(in.good(), label);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string validateInstalledIcon(const std::string &path, const Fail &fail,
                                  const char *tooLarge, const char *invalid) {
    std::error_code ec;
    fail.require(fs::is_regular_file(path, ec), tooLarge);
    const auto sz = fs::file_size(path, ec);
    fail.require(!ec && sz <= std::uint64_t(PackStore::kMaxIconBytes), tooLarge);
    std::ifstream in(path, std::ios::binary);
    fail.require(in.good(), invalid);
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
    validatePngIcon(bytes.data(), bytes.size(), fail, invalid);
    return path;
}

void writeFileStrict(const std::string &path, const unsigned char *bytes, std::size_t n,
                     const Fail &fail) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    fail.require(f != nullptr, "Cannot write pack file");
    const bool ok = n == 0 || std::fwrite(bytes, 1, n, f) == n;
    std::fclose(f);
    fail.require(ok, "Cannot write pack file");
}

std::string uniqueSuffix() {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08llx",
                  static_cast<unsigned long long>(rng() & 0xFFFFFFFFu));
    return buf;
}

}  // namespace

// ------------------------------------------------------------ PackStore
std::vector<PackInfo> PackStore::scan() const {
    const Fail fail(translator_);
    std::error_code ec;
    fs::create_directories(root_, ec);
    std::vector<fs::path> children;
    for (const auto &entry : fs::directory_iterator(root_, ec))
        if (entry.is_directory(ec)) children.push_back(entry.path());
    std::sort(children.begin(), children.end());
    for (const auto &child : children) {
        const std::string name = child.filename().string();
        if (name.rfind(".tmp-", 0) == 0 || name.rfind(".old-", 0) == 0)
            fs::remove_all(child, ec);
    }
    std::vector<PackInfo> packs;
    for (const auto &child : children) {
        if (!isValidPackId(child.filename().string())) continue;
        try {
            packs.push_back(load(child.string()));
        } catch (const std::exception &) {
            // Never let a damaged pack break the app.
        }
        (void)fail;
    }
    return packs;
}

PackInfo PackStore::importZip(const std::string &zipPath) {
    const Fail fail(translator_);
    MappedFile zip;
    fail.require(zip.open(zipPath), "Missing ZIP file");
    fail.require(zip.data != nullptr, "Cannot read ZIP file");

    auto raw = parseZip(zip.data, zip.size, fail);
    fail.require(raw.size() <= std::size_t(kMaxEntries), "Too many ZIP entries");

    // Canonicalize names first (strip leading "./"), then tolerate the
    // two shapes real-world archivers produce: a single wrapper folder
    // around the pack (compressing the pack folder in Explorer/Finder
    // yields "<folder>/pack.json" instead of a root pack.json) and OS
    // junk entries (__MACOSX/ resource forks, .DS_Store). A pack whose
    // files already sit at the root is used as-is. Sibling junk outside
    // the wrapper (Finder adds __MACOSX/ next to the folder) is ignored.
    struct NamedEntry {
        std::string name;
        const ZipEntry *entry;
        bool directory;
    };
    std::vector<NamedEntry> named;
    named.reserve(raw.size());
    for (const auto &entry : raw)
        named.push_back({stripDotSlash(entry.name), &entry, entry.directory});

    std::string prefix;
    bool packAtRoot = false;
    for (const auto &item : named)
        if (!item.directory && item.name == "pack.json") packAtRoot = true;
    if (!packAtRoot) {
        std::set<std::string> wrappers;
        for (const auto &item : named) {
            if (item.directory || isJunkEntry(item.name)) continue;
            const std::size_t slash = item.name.find('/');
            if (slash == std::string::npos || slash == 0) continue;
            if (item.name.compare(slash + 1, std::string::npos, "pack.json") != 0) continue;
            const std::string comp = item.name.substr(0, slash);
            if (isSafeEntryName(comp)) wrappers.insert(comp);
        }
        if (wrappers.size() == 1) {
            const std::string cand = *wrappers.begin() + "/";
            bool allUnder = true;
            for (const auto &item : named) {
                if (isJunkEntry(item.name)) continue;
                if (item.name.rfind(cand, 0) != 0) { allUnder = false; break; }
            }
            if (allUnder) prefix = cand;
        }
    }

    std::map<std::string, ZipEntry> entries;
    std::set<std::string> seen;
    std::int64_t totalUncompressed = 0;
    for (const auto &item : named) {
        std::string name = item.name;
        if (!prefix.empty() && name.rfind(prefix, 0) == 0) name.erase(0, prefix.size());
        const bool junk = isJunkEntry(name) || isJunkEntry(item.name);
        if (item.directory) {
            if (junk) continue;
            std::string dir = name;
            while (!dir.empty() && dir.back() == '/') dir.pop_back();
            dir = stripDotSlash(dir);
            fail.require(dir.empty() || dir == "." || dir == "models" || dir == "icons",
                         "Unexpected directory in ZIP");
            continue;
        }
        name = stripDotSlash(name);
        fail.require(isSafeEntryName(name), "Unsafe ZIP path");
        fail.require(!seen.count(name), "Duplicate ZIP entry");
        seen.insert(name);
        totalUncompressed += std::int64_t(item.entry->size);
        fail.require(totalUncompressed <= kMaxTotalUncompressed, "Pack exceeds 2 GiB");
        if (junk) continue;
        ZipEntry normalized = *item.entry;
        normalized.name = name;
        entries[name] = normalized;
    }

    auto findBytes = [&](const std::string &name, const char *label) {
        auto it = entries.find(name);
        fail.require(it != entries.end(), label);
        fail.require(it->second.size <= std::uint64_t(kMaxMetadataBytes), label);
        std::vector<unsigned char> bytes;
        extractEntry(zip.data, zip.size, it->second, nullptr, &bytes, nullptr, fail);
        return bytes;
    };
    auto asString = [](const std::vector<unsigned char> &b) {
        return std::string(reinterpret_cast<const char *>(b.data()), b.size());
    };

    const auto packBytes = findBytes("pack.json", "Missing pack.json (files must be at ZIP root)");
    const PackMeta meta = parsePackJson(asString(packBytes), fail);
    fail.require(meta.packId != kOfficialPackId,
                 "Official Flamingo voices are already built in; this pack was not imported");
    const auto catalogBytes =
        findBytes("voice-catalog.json", "Missing voice-catalog.json (files must be at ZIP root)");
    std::vector<PackVoice> voices;
    parseCatalog(asString(catalogBytes), voices, fail);

    std::set<std::string> catalogVoiceIds;
    for (const auto &v : voices) catalogVoiceIds.insert(v.id);
    for (const auto &kv : entries) {
        const std::string &name = kv.first;
        if (name == "pack.json" || name == "voice-catalog.json" || name == "icon.png") continue;
        if (name.rfind("icons/", 0) == 0) {
            const std::string iconName = name.substr(6);
            fail.require(iconName.find('/') == std::string::npos &&
                             iconName.size() > 4 && iconName.ends_with(".png") &&
                             catalogVoiceIds.count(iconName.substr(0, iconName.size() - 4)),
                         "Unexpected entry in ZIP");
            continue;
        }
        fail.require(name.rfind("models/", 0) == 0, "Unexpected entry in ZIP");
    }

    std::vector<unsigned char> iconBytes;
    const bool hasIcon = entries.count("icon.png") != 0;
    if (hasIcon) {
        fail.require(entries["icon.png"].size <= std::uint64_t(kMaxIconBytes),
                     "PNG icon too large");
        extractEntry(zip.data, zip.size, entries["icon.png"], nullptr, &iconBytes, nullptr, fail);
        validatePngIcon(iconBytes.data(), iconBytes.size(), fail, "Invalid PNG icon: icon.png");
    }
    std::map<std::string, std::vector<unsigned char>> voiceIconBytes;
    for (const auto &voice : voices) {
        const std::string entryName = "icons/" + voice.id + ".png";
        if (!entries.count(entryName)) continue;
        fail.require(entries[entryName].size <= std::uint64_t(kMaxIconBytes),
                     "PNG icon too large");
        std::vector<unsigned char> bytes;
        extractEntry(zip.data, zip.size, entries[entryName], nullptr, &bytes, nullptr, fail);
        validatePngIcon(bytes.data(), bytes.size(), fail, "Invalid PNG icon");
        voiceIconBytes[voice.id] = std::move(bytes);
    }
    std::set<std::string> modelNames;
    for (const auto &kv : entries)
        if (kv.first.rfind("models/", 0) == 0) modelNames.insert(kv.first.substr(7));
    for (const auto &name : modelNames)
        fail.require(name.find('/') == std::string::npos, "Unexpected entry in ZIP");
    const auto expected = expectedModels(modelNames, voices.size(), fail);
    for (const auto &kv : expected)
        fail.require(entries["models/" + kv.first].size == std::uint64_t(kv.second),
                     "Invalid model file size");

    std::error_code ec;
    fs::create_directories(root_, ec);
    const fs::path destination = fs::path(root_) / meta.packId;
    if (fs::exists(destination)) {
        bool existingValid = false;
        std::string existingVersion;
        try {
            existingVersion = load(destination.string()).version;
            existingValid = true;
        } catch (...) {
            // Corrupt existing install: replacement is allowed.
        }
        if (existingValid)
            fail.require(compareVersions(meta.version, existingVersion) >= 0,
                         "Older version than installed pack");
    }

    const std::string stagingName = ".tmp-" + meta.packId + "-" + uniqueSuffix();
    const fs::path staging = fs::path(root_) / stagingName;
    bool staged = false;
    try {
        fail.require(fs::create_directories(staging / "models", ec), "Cannot create staging directory");
        staged = true;
        std::map<std::string, std::string> hashes;
        for (const auto &kv : expected) {
            std::FILE *out = std::fopen((staging / "models" / kv.first).string().c_str(), "wb");
            fail.require(out != nullptr, "Cannot write pack file");
            Sha256 hash;
            try {
                extractEntry(zip.data, zip.size, entries["models/" + kv.first], out, nullptr,
                             &hash, fail);
            } catch (...) {
                std::fclose(out);
                throw;
            }
            const bool closedOk = std::fclose(out) == 0;
            fail.require(closedOk, "Cannot write pack file");
            hashes[kv.first] = hash.hexDigest();
        }
        writeFileStrict((staging / "pack.json").string(), packBytes.data(), packBytes.size(), fail);
        writeFileStrict((staging / "voice-catalog.json").string(), catalogBytes.data(),
                        catalogBytes.size(), fail);
        if (hasIcon)
            writeFileStrict((staging / "icon.png").string(), iconBytes.data(), iconBytes.size(), fail);
        if (!voiceIconBytes.empty()) {
            fail.require(fs::create_directories(staging / "icons", ec),
                         "Cannot create staging icons directory");
            for (const auto &kv : voiceIconBytes)
                writeFileStrict((staging / "icons" / (kv.first + ".png")).string(),
                                kv.second.data(), kv.second.size(), fail);
        }
        std::string manifest = "{";
        bool first = true;
        for (const auto &kv : hashes) {
            if (!first) manifest += ",";
            first = false;
            manifest += jsonEscape(kv.first) + ":" + jsonEscape(kv.second);
        }
        manifest += "}";
        writeFileStrict((staging / "models" / "manifest.json").string(),
                        reinterpret_cast<const unsigned char *>(manifest.data()),
                        manifest.size(), fail);

        if (fs::exists(destination)) {
            const std::string previousName = ".old-" + meta.packId + "-" + uniqueSuffix();
            fs::rename(destination, fs::path(root_) / previousName, ec);
            fail.require(!ec, "Cannot replace pack");
            std::error_code ec2;
            fs::rename(staging, destination, ec2);
            if (ec2) {
                std::error_code ec3;
                fs::rename(fs::path(root_) / previousName, destination, ec3);
                fail.require(false, "Cannot install pack");
            }
            fs::remove_all(fs::path(root_) / previousName, ec);
            staged = false;
        } else {
            fs::rename(staging, destination, ec);
            fail.require(!ec, "Cannot install pack");
            staged = false;
        }
    } catch (...) {
        if (staged) {
            std::error_code ec4;
            fs::remove_all(staging, ec4);
        }
        throw;
    }
    return load(destination.string());
}

bool PackStore::remove(const std::string &packId) {
    if (!isValidPackId(packId) || packId == kOfficialPackId) return false;
    std::error_code ec;
    const fs::path canonicalRoot = fs::canonical(root_, ec);
    if (ec) return false;
    const fs::path target = fs::path(root_) / packId;
    const fs::path canonicalTarget = fs::canonical(target, ec);
    if (ec) return false;
    if (canonicalTarget.parent_path() != canonicalRoot) return false;
    return fs::remove_all(canonicalTarget, ec) > 0 && !ec;
}

PackInfo PackStore::load(const std::string &directory) const {
    const Fail fail(translator_);
    const PackMeta meta =
        parsePackJson(readInstalled(directory + "/pack.json", fail, "Missing pack.json"), fail);
    fail.require(meta.packId != kOfficialPackId, "Official pack is built in, not a runtime pack");
    fail.require(meta.packId == fs::path(directory).filename().string(),
                 "Pack directory mismatch");
    std::vector<PackVoice> voices;
    parseCatalog(readInstalled(directory + "/voice-catalog.json", fail,
                               "Missing voice-catalog.json"),
                 voices, fail);
    const fs::path modelsDir = fs::path(directory) / "models";
    std::set<std::string> files;
    std::map<std::string, std::int64_t> actual;
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(modelsDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (name == "manifest.json") continue;
        files.insert(name);
        actual[name] = std::int64_t(entry.file_size(ec));
    }
    const auto expected = expectedModels(files, voices.size(), fail);
    for (const auto &kv : expected)
        fail.require(actual[kv.first] == kv.second, "Invalid model file size");

    PackInfo pack;
    pack.packId = meta.packId;
    pack.name = meta.name;
    pack.version = meta.version;
    pack.voices = voices;
    pack.directory = directory;
    pack.modelsDir = modelsDir.string();
    if (fs::exists(fs::path(directory) / "icon.png"))
        pack.iconPath = validateInstalledIcon(directory + "/icon.png", fail,
                                              "PNG icon too large: icon.png",
                                              "Invalid PNG icon: icon.png");
    const fs::path iconsDir = fs::path(directory) / "icons";
    if (fs::is_directory(iconsDir, ec)) {
        std::set<std::string> voiceIds;
        for (const auto &v : voices) voiceIds.insert(v.id);
        for (const auto &entry : fs::directory_iterator(iconsDir, ec)) {
            fail.require(entry.is_regular_file(ec) &&
                             entry.path().extension() == ".png",
                         "Unexpected icon entry");
            const std::string stem = entry.path().stem().string();
            fail.require(voiceIds.count(stem), "Icon for unknown voice");
            pack.voiceIconPaths[stem] = validateInstalledIcon(entry.path().string(), fail,
                                                              "PNG icon too large",
                                                              "Invalid PNG icon");
        }
    }
    return pack;
}

std::string defaultPacksRootFor(const std::string &dataHome, const std::string &fallbackDir) {
    if (!dataHome.empty()) return dataHome + "/Voracle/voice-packs";
    return fallbackDir + "/voice-packs";
}

Catalog loadCatalog(const std::string &builtinJson, const std::string &packsRoot,
                    PackStore::Translator translator) {
    const Fail fail(translator);
    Catalog catalog;
    Json builtin;
    fail.require(parseJson(builtinJson, builtin) && builtin.type == Json::Type::Object,
                 "Invalid voice catalog");
    const Json *arr = builtin.find("voices");
    std::vector<CatalogVoice> builtinVoices;
    if (arr && arr->type == Json::Type::Array) {
        for (const auto &e : arr->array) {
            CatalogVoice voice;
            const Json *id = e.find("id");
            const Json *label = e.find("label");
            voice.id = (id && id->type == Json::Type::String) ? id->str : "";
            voice.label = (label && label->type == Json::Type::String) ? label->str : "";
            int sp = 0, pi = 0;
            if (jsonInt(e.find("speaker"), sp)) voice.speaker = sp;
            if (jsonInt(e.find("pitch"), pi)) voice.pitch = pi;
            voice.builtin = true;
            builtinVoices.push_back(voice);
        }
    }
    PackStore store(packsRoot, translator);
    catalog.packs = store.scan();
    std::vector<CatalogVoice> packVoices;
    for (const auto &pack : catalog.packs) {
        for (const auto &pv : pack.voices) {
            CatalogVoice voice;
            voice.id = namespacedId(pack.packId, pv.id);
            voice.label = pv.label;
            voice.speaker = pv.speaker;
            voice.pitch = pv.pitch;
            voice.packId = pack.packId;
            voice.modelsDir = pack.modelsDir;
            auto it = pack.voiceIconPaths.find(pv.id);
            if (it != pack.voiceIconPaths.end()) voice.iconPath = it->second;
            voice.builtin = false;
            packVoices.push_back(voice);
        }
    }
    catalog.voices = builtinVoices;
    catalog.voices.insert(catalog.voices.end(), packVoices.begin(), packVoices.end());
    const Json *def = builtin.find("default_voice");
    const std::string defaultId = (def && def->type == Json::Type::String) ? def->str : "";
    catalog.defaultVoice = builtinVoices.empty() ? CatalogVoice{} : builtinVoices.front();
    for (const auto &v : builtinVoices)
        if (v.id == defaultId) { catalog.defaultVoice = v; break; }
    return catalog;
}

// ------------------------------------------------------------- voice bank
std::string sha256File(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    Sha256 hash;
    std::vector<char> buf(1 << 16);
    while (in.read(buf.data(), std::streamsize(buf.size())) || in.gcount() > 0)
        hash.update(reinterpret_cast<const unsigned char *>(buf.data()), std::size_t(in.gcount()));
    return in.bad() ? std::string() : hash.hexDigest();
}

namespace {

// The index comes from the network: every field is checked before use.
bool bankInt(const Json &o, const char *key, double lo, double hi, std::int64_t &out) {
    const Json *v = o.find(key);
    if (!v || v->type != Json::Type::Number || !(v->number >= lo && v->number <= hi) ||
        v->number != std::floor(v->number))
        return false;
    out = std::int64_t(v->number);
    return true;
}
bool bankString(const Json &o, const char *key, std::string &out) {
    const Json *v = o.find(key);
    if (!v || v->type != Json::Type::String || v->str.empty() || v->str.size() > 64) return false;
    for (unsigned char c : v->str)
        if (c < 0x20 || c == 0x7f) return false;
    out = v->str;
    return true;
}
bool bankFile(const Json *o, std::int64_t maxSize, BankFile &out) {
    if (!o || !bankString(*o, "file", out.name) || !bankInt(*o, "size", 1, double(maxSize), out.size) ||
        !bankString(*o, "sha256", out.sha256) || out.sha256.size() != 64)
        return false;
    for (char c : out.sha256)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    for (char c : out.name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) return false;
    return out.name.front() != '.' && out.name.find("..") == std::string::npos;
}

}  // namespace

bool parseBankIndex(const std::string &json, BankIndex &out) {
    Json doc;
    std::int64_t n = 0;
    if (json.size() > 4u * 1024 * 1024 || !parseJson(json, doc) || !bankInt(doc, "schema_version", 1, 1, n))
        return false;
    BankIndex result;
    const Json *shared = doc.find("shared"), *voices = doc.find("voices");
    if (!shared || shared->type != Json::Type::Array || shared->array.size() != 3 || !voices ||
        voices->type != Json::Type::Array || voices->array.empty() || voices->array.size() > 4096 ||
        !bankFile(doc.find("portraits"), 64 * 1024 * 1024, result.portraits))
        return false;
    // Same exact sizes as imported packs: the engine trusts them.
    const std::pair<const char *, std::int64_t> expected[] = {
        {"phone.weights", 14541440}, {"pitch.weights", 7019116}, {"vocoder-shared-v1.weights", 17465356}};
    for (std::size_t i = 0; i < 3; ++i) {
        BankFile f;
        if (!bankFile(&shared->array[i], expected[i].second, f) || f.name != expected[i].first ||
            f.size != expected[i].second)
            return false;
        result.shared.push_back(f);
    }
    std::set<std::string> ids;
    for (const Json &o : voices->array) {
        BankVoice v;
        std::string id, gender;
        std::int64_t speaker = 0, pitch = 0;
        const Json *portrait = o.find("portrait");
        if (!bankString(o, "id", id) || !bankString(o, "label", v.label) || !bankString(o, "gender", gender) ||
            !bankInt(o, "speaker", 0, 4095, speaker) || !bankInt(o, "pitch", -12, 12, pitch) ||
            !bankFile(o.find("model"), 1573888, v.model) || v.model.size != 1573888 ||
            v.model.name != "speaker-" + std::to_string(speaker) + ".weights" ||
            !bankFile(o.find("preview"), 1024 * 1024, v.preview) || !portrait ||
            !bankInt(*portrait, "offset", 0, double(result.portraits.size), v.portraitOffset) ||
            !bankInt(*portrait, "size", 1, double(result.portraits.size), v.portraitSize) ||
            v.portraitOffset + v.portraitSize > result.portraits.size)
            return false;
        for (char c : id)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
        if (!ids.insert(id).second) return false;
        v.id = "cloud:" + id;
        v.female = gender == "f";
        v.speaker = int(speaker);
        v.pitch = int(pitch);
        result.voices.push_back(v);
    }
    out = std::move(result);
    return true;
}

}  // namespace voracle::core
