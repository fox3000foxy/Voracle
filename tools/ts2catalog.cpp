// Compile a Qt Linguist .ts translation file into the compact binary
// catalog read by core/text-catalog.hpp (shared by the Qt and FLTK
// frontends so both localize identically).
//
// Usage: ts2catalog <input.ts> <output.bin>
// Parsing is intentionally minimal: <source>/<translation> pairs in
// document order, XML entities unescaped. Unfinished translations are
// skipped (Qt falls back to the source string for them). The output is
// sorted by source key with first-wins duplicates, matching the reader.
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string readAll(const char *path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string xmlUnescape(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '&') {
            const std::size_t semi = s.find(';', i);
            if (semi != std::string::npos && semi - i <= 10) {
                const std::string ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out += '&'; i = semi + 1; continue; }
                if (ent == "lt") { out += '<'; i = semi + 1; continue; }
                if (ent == "gt") { out += '>'; i = semi + 1; continue; }
                if (ent == "quot") { out += '"'; i = semi + 1; continue; }
                if (ent == "apos") { out += '\''; i = semi + 1; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    unsigned long cp = 0;
                    bool ok = true;
                    if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) {
                        for (std::size_t k = 2; k < ent.size(); ++k) {
                            const char c = ent[k];
                            cp *= 16;
                            if (c >= '0' && c <= '9') cp += unsigned(c - '0');
                            else if (c >= 'a' && c <= 'f') cp += unsigned(c - 'a' + 10);
                            else if (c >= 'A' && c <= 'F') cp += unsigned(c - 'A' + 10);
                            else ok = false;
                        }
                    } else {
                        for (std::size_t k = 1; k < ent.size(); ++k) {
                            if (ent[k] < '0' || ent[k] > '9') ok = false;
                            else cp = cp * 10 + unsigned(ent[k] - '0');
                        }
                    }
                    if (ok && cp < 0x110000) {
                        if (cp < 0x80) out += char(cp);
                        else if (cp < 0x800) {
                            out += char(0xC0 | (cp >> 6));
                            out += char(0x80 | (cp & 0x3F));
                        } else if (cp < 0x10000) {
                            out += char(0xE0 | (cp >> 12));
                            out += char(0x80 | ((cp >> 6) & 0x3F));
                            out += char(0x80 | (cp & 0x3F));
                        } else {
                            out += char(0xF0 | (cp >> 18));
                            out += char(0x80 | ((cp >> 12) & 0x3F));
                            out += char(0x80 | ((cp >> 6) & 0x3F));
                            out += char(0x80 | (cp & 0x3F));
                        }
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        out += s[i++];
    }
    return out;
}

void putU16(std::string &out, unsigned v) {
    out += char(v & 0xFF);
    out += char((v >> 8) & 0xFF);
}
void putU32(std::string &out, unsigned long v) {
    for (int i = 0; i < 4; ++i) out += char((v >> (8 * i)) & 0xFF);
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: ts2catalog <input.ts> <output.bin>\n");
        return 2;
    }
    const std::string xml = readAll(argv[1]);
    if (xml.empty()) {
        std::fprintf(stderr, "ts2catalog: cannot read %s\n", argv[1]);
        return 1;
    }
    std::vector<std::pair<std::string, std::string>> entries;
    std::size_t pos = 0;
    while (true) {
        const std::size_t s0 = xml.find("<source>", pos);
        if (s0 == std::string::npos) break;
        const std::size_t s1 = xml.find("</source>", s0);
        if (s1 == std::string::npos) break;
        const std::string source = xml.substr(s0 + 8, s1 - (s0 + 8));
        std::size_t t0 = xml.find("<translation", s1);
        if (t0 == std::string::npos) break;
        const std::size_t tOpenEnd = xml.find('>', t0);
        if (tOpenEnd == std::string::npos) break;
        const std::string openTag = xml.substr(t0, tOpenEnd - t0 + 1);
        if (openTag.find("type=\"unfinished\"") != std::string::npos ||
            openTag.find("type=\"vanished\"") != std::string::npos) {
            pos = tOpenEnd + 1;
            continue;
        }
        const std::size_t t1 = xml.find("</translation>", tOpenEnd);
        if (t1 == std::string::npos) break;
        const std::string trans = xml.substr(tOpenEnd + 1, t1 - (tOpenEnd + 1));
        pos = t1 + 15;
        std::string key = xmlUnescape(source);
        std::string val = xmlUnescape(trans);
        if (key.empty() || key.size() > 0xFFFF || val.size() > 0xFFFF) continue;
        entries.push_back({key, val});
    }
    std::sort(entries.begin(), entries.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<std::pair<std::string, std::string>> dedup;
    for (auto &e : entries) {
        if (!dedup.empty() && dedup.back().first == e.first) continue;
        dedup.push_back(std::move(e));
    }
    std::string out = "VRCLOCT1";
    putU32(out, dedup.size());
    for (const auto &e : dedup) {
        putU16(out, unsigned(e.first.size()));
        putU16(out, unsigned(e.second.size()));
        out += e.first;
        out += e.second;
    }
    std::FILE *f = std::fopen(argv[2], "wb");
    if (!f) {
        std::fprintf(stderr, "ts2catalog: cannot write %s\n", argv[2]);
        return 1;
    }
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok ? 0 : 1;
}
