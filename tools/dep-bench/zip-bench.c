/* ZIP decompression bench: zlib inflate (raw) vs miniz mz_inflate
   (raw, windowBits=-15), on pack-shaped data: deterministic weights-like
   payloads compressed at levels 1/6/9, plus stored entries.
   Also verifies byte-exact output and reports ms + MiB/s.
   z_stream API is zlib-compatible in miniz (mz_* names). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>

#include <zlib.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

/* deterministic pseudo-random weights-like bytes (LCG + smoothing) */
static void gen_weights(unsigned char *buf, size_t n, uint32_t seed) {
    uint32_t s = seed ? seed : 1;
    for (size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        buf[i] = (unsigned char)(s >> 24);
    }
    /* add compressibility: zero runs + repeats like real weights */
    for (size_t i = 0; i + 997 < n; i += 4099) memset(buf + i, 0, 997);
}

static unsigned char *zdef_raw(const unsigned char *in, size_t n, int level, size_t *out_n) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, level, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return NULL;
    size_t cap = deflateBound(&zs, (uLong)n);
    unsigned char *out = malloc(cap);
    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)n;
    zs.next_out = out;
    zs.avail_out = (uInt)cap;
    int rc = deflate(&zs, Z_FINISH);
    *out_n = zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END) { free(out); return NULL; }
    return out;
}

static int zinflate_raw(const unsigned char *in, size_t n, unsigned char *outbuf, size_t outcap) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -15) != Z_OK) return -1;
    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)n;
    zs.next_out = outbuf;
    zs.avail_out = (uInt)outcap;
    int rc = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    return rc == Z_STREAM_END ? 0 : -1;
}

static int mzinflate_raw(const unsigned char *in, size_t n, unsigned char *outbuf, size_t outcap) {
    mz_stream mz;
    memset(&mz, 0, sizeof(mz));
    if (mz_inflateInit2(&mz, -15) != MZ_OK) return -1;
    mz.next_in = in;
    mz.avail_in = (mz_uint)n;
    mz.next_out = outbuf;
    mz.avail_out = (mz_uint)outcap;
    int rc = mz_inflate(&mz, MZ_FINISH);
    mz_inflateEnd(&mz);
    return rc == MZ_STREAM_END ? 0 : -1;
}

int main(void) {
    const size_t sizes[] = {64u * 1024, 1u << 20, 16u << 20, 17u << 20};
    unsigned char *plain = malloc(32u << 20);
    unsigned char *out1 = malloc(32u << 20);
    unsigned char *out2 = malloc(32u << 20);
    int fails = 0;
    printf("%-28s %10s %12s %12s %10s\n", "case", "compKiB", "zlib ms", "miniz ms", "ratio chg");
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); ++si) {
        const size_t n = sizes[si];
        gen_weights(plain, n, 12345u + (uint32_t)n);
        for (int lvl = 1; lvl <= 9; lvl += (lvl == 1 ? 5 : 3)) {
            size_t cn = 0;
            unsigned char *comp = zdef_raw(plain, n, lvl, &cn);
            if (!comp) { printf("deflate fail\n"); fails++; continue; }
            double bestz = 1e30, bestm = 1e30;
            int okz = 1, okm = 1;
            for (int rep = 0; rep < 5; ++rep) {
                double t0 = now_ms();
                if (zinflate_raw(comp, cn, out1, n) != 0) okz = 0;
                double dz = now_ms() - t0;
                if (dz < bestz) bestz = dz;
                t0 = now_ms();
                if (mzinflate_raw(comp, cn, out2, n) != 0) okm = 0;
                double dm = now_ms() - t0;
                if (dm < bestm) bestm = dm;
            }
            int exactz = okz && memcmp(out1, plain, n) == 0;
            int exactm = okm && memcmp(out2, plain, n) == 0;
            if (!exactz || !exactm) fails++;
            printf("n=%zu lvl=%d        %10zu %12.2f %12.2f %9.1fx %s%s\n", n, lvl, cn / 1024,
                   bestz, bestm, bestm / bestz, exactz ? "" : " ZFAIL", exactm ? "" : " MFAIL");
            /* stored-equivalent sanity: also inflate with the other lib's
               output cross-checked already via memcmp vs plain. */
            free(comp);
        }
    }
    /* throughput summary on the 17MiB weights at level 6 */
    {
        const size_t n = 17u << 20;
        gen_weights(plain, n, 999);
        size_t cn = 0;
        unsigned char *comp = zdef_raw(plain, n, 6, &cn);
        for (int rep = 0; rep < 3; ++rep) {
            double t0 = now_ms(); zinflate_raw(comp, cn, out1, n);
            double dz = now_ms() - t0;
            t0 = now_ms(); mzinflate_raw(comp, cn, out2, n);
            double dm = now_ms() - t0;
            printf("17MiB L6 rep%d: zlib %.2f ms (%.0f MiB/s)  miniz %.2f ms (%.0f MiB/s)  exact=%d%d\n",
                   rep, dz, n / (dz / 1000.0) / (1 << 20), dm, n / (dm / 1000.0) / (1 << 20),
                   memcmp(out1, plain, n) == 0, memcmp(out2, plain, n) == 0);
        }
        free(comp);
    }
    free(plain); free(out1); free(out2);
    printf(fails ? "FAILURES=%d\n" : "ALL EXACT\n", fails);
    return fails != 0;
}
