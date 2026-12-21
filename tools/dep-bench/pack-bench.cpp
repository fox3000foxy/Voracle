// libdeflate vs zlib decompression on REAL pack data (Official Flamingo
// pack weights, method-8 entries). Verifies byte-exact output vs the
// stored raw bytes and reports wall time per entry.
#include <libdeflate.h>
#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static std::vector<unsigned char> readFile(const char *path, std::size_t offset, std::size_t n) {
    std::vector<unsigned char> buf(n);
    std::FILE *f = std::fopen(path, "rb");
    if (!f) return {};
    std::fseek(f, long(offset), SEEK_SET);
    const std::size_t got = std::fread(buf.data(), 1, n, f);
    std::fclose(f);
    buf.resize(got);
    return buf;
}

struct Entry {
    const char *name;
    std::size_t dataOffset;  // compressed data start in file
};

int main(int argc, char **argv) {
    const char *zipPath = argc > 1 ? argv[1] : "/partitions/donnees/builds/voracle-245/release/Official-Flamingo-Pack.zip";
    // Local-header scan for the big entries (test harness convenience;
    // sizes verified against central directory by the caller script).
    std::FILE *f = std::fopen(zipPath, "rb");
    if (!f) { std::printf("cannot open %s\n", zipPath); return 1; }
    std::fseek(f, 0, SEEK_END);
    const long total = std::ftell(f);
    std::fclose(f);
    std::vector<unsigned char> whole = readFile(zipPath, 0, std::size_t(total));
    struct Loc { std::string name; std::size_t dataOff; std::uint32_t comp, raw; std::uint16_t method; };
    std::vector<Loc> locs;
    for (std::size_t i = 0; i + 30 <= whole.size();) {
        if (std::memcmp(whole.data() + i, "PK\x03\x04", 4) != 0) { ++i; continue; }
        auto u16 = [&](std::size_t o) { return std::uint16_t(whole[o] | (whole[o + 1] << 8)); };
        auto u32 = [&](std::size_t o) {
            return std::uint32_t(whole[o]) | (std::uint32_t(whole[o + 1]) << 8) |
                   (std::uint32_t(whole[o + 2]) << 16) | (std::uint32_t(whole[o + 3]) << 24);
        };
        const std::uint16_t method = u16(i + 8);
        const std::uint32_t comp = u32(i + 18), raw = u32(i + 22);
        const std::uint16_t nl = u16(i + 26), el = u16(i + 28);
        if (i + 30 + nl + el > whole.size()) break;
        std::string name(reinterpret_cast<const char *>(whole.data() + i + 30), nl);
        locs.push_back({name, i + 30 + nl + el, comp, raw, method});
        i += 30 + nl + el + comp;
    }
    std::printf("pack entries=%zu file=%ld bytes\n", locs.size(), total);

    libdeflate_decompressor *dec = libdeflate_alloc_decompressor();
    long long totZ = 0, totD = 0;
    int fails = 0;
    std::vector<unsigned char> plain(static_cast<std::size_t>(18) << 20);
    for (const auto &e : locs) {
        if (e.method != 8 || e.raw == 0) continue;
        const unsigned char *comp = whole.data() + e.dataOff;
        // zlib raw inflate, 3 reps
        double bestZ = 1e30;
        for (int rep = 0; rep < 3; ++rep) {
            z_stream zs{};
            inflateInit2(&zs, -15);
            zs.next_in = const_cast<Bytef *>(comp);
            zs.avail_in = e.comp;
            zs.next_out = plain.data();
            zs.avail_out = e.raw;
            const auto t0 = std::chrono::steady_clock::now();
            const int rc = inflate(&zs, Z_FINISH);
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0)
                                  .count();
            inflateEnd(&zs);
            if (rc != Z_STREAM_END) { std::printf("zlib FAIL %s rc=%d\n", e.name.c_str(), rc); fails++; }
            if (ms < bestZ) bestZ = ms;
        }
        const std::vector<unsigned char> expectZ(plain.begin(), plain.begin() + e.raw);
        // libdeflate zlib-format decompress needs zlib wrapper; packs are
        // raw deflate: use libdeflate_gzip_decompress? No: deflate raw API
        // is libdeflate_deflate_decompress on gzip/zlib-less stream? The
        // documented entry points: libdeflate_zlib_decompress (zlib
        // wrapper) and libdeflate_gzip_decompress. For raw DEFLATE use
        // libdeflate_decompress with the raw flag via zlib_decompress on
        // a locally wrapped stream is wrong. Correct: libdeflate exposes
        // raw inflate through libdeflate_gzip_decompress only with gzip
        // header. Instead, feed with zlib wrapper synthesised? Simpler:
        // use libdeflate_deflate_decompress if available in this build.
        double bestD = 1e30;
        int okD = 0;
        std::vector<unsigned char> plainD(e.raw);
        {
            // libdeflate 1.23: raw deflate via
            // libdeflate_decompress_ex? Check symbol at link time; here we
            // use the documented raw entry: libdeflate_gzip_decompress
            // needs gzip header (zip entries don't have it), so fall back
            // to wrapping: build a zlib stream header + adler32 is
            // unknown. -> use libdeflate_deflate_decompress if present.
            const auto t0 = std::chrono::steady_clock::now();
            enum libdeflate_result r = libdeflate_deflate_decompress(
                dec, comp, e.comp, plainD.data(), e.raw, nullptr);
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0)
                                  .count();
            bestD = ms;
            okD = (r == LIBDEFLATE_SUCCESS);
            if (!okD) std::printf("libdeflate FAIL %s r=%d\n", e.name.c_str(), int(r));
        }
        const bool exact = plainD == expectZ;
        if (!exact) fails++;
        totZ += (long long)(bestZ * 1000);
        totD += (long long)(bestD * 1000);
        std::printf("%-42s raw=%8u comp=%8u zlib=%7.2fms libdeflate=%7.2fms ratio=%.2fx exact=%d\n",
                    e.name.c_str(), e.raw, e.comp, bestZ, bestD, bestD / bestZ, int(exact));
    }
    libdeflate_free_decompressor(dec);
    std::printf("TOTAL zlib=%.1fms libdeflate=%.1fms fails=%d\n", totZ / 1000.0, totD / 1000.0, fails);
    return fails != 0;
}
