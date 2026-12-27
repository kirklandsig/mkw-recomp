// 4x4 texels of half floats as one ASTC 4x4 HDR block (16 bytes, as a BC6H block): BC6H on a GPU without BC but with
// textureCompressionASTC_HDR (Mali). Decoded to RGBA16F the game's lightmaps take 8 times their size, 3 GB of the title
// screen's 4.4 (26/12/2026). One partition, 8 weight levels, endpoint mode 11 (HDR RGB direct) at 8 bits a value: the
// line of the principal axis through the texels in ASTC's logarithmic space, the finest of the mode's eight field splits
// that holds the endpoints. Written from the format's specification (Khronos Data Format 1.3, "ASTC").
#include <stdint.h>
#include <string.h>

#include "vk_astc_hdr.h"

// A half float (>= 0) as ASTC's 16 bit logarithmic value: the inverse of the decoder's piecewise mantissa.
static inline int half_lns(uint16_t h) {
    if (h & 0x8000) return 0;
    if (h > 0x7bff) h = 0x7bff;
    int mt = (h & 0x3ff) << 3, mc = mt < 1536 ? mt / 3 : mt < 5632 ? (mt + 512) >> 2 : (mt + 2048) / 5;
    return (h >> 10) << 11 | mc;
}

static inline int clamp12(int v) { return v < 0 ? 0 : v > 0xfff ? 0xfff : v; }

// Bits of the fields a, b0/b1, c and d0/d1 in the eight splits, their unit being 1 << shift of the 12 bit endpoint.
static const uint8_t abits[8] = {9, 9, 10, 10, 11, 11, 12, 12}, bbits[8] = {7, 8, 6, 7, 8, 6, 7, 6},
                     cbits[8] = {6, 6, 7, 7, 6, 8, 7, 7}, dbits[8] = {7, 6, 7, 6, 5, 6, 5, 6};

// The endpoints lo and hi (12 bit) as the six bytes v; the ones the decoder makes of them back into lo and hi. hi's
// largest component must not be below lo's.
static void endpoints(int lo[3], int hi[3], uint8_t v[6]) {
    int m = hi[1] > hi[0] ? 1 : 0;
    if (hi[2] > hi[m]) m = 2;
    const int i1 = m == 1 ? 0 : 1, i2 = m == 2 ? 0 : 2;   // the decoder swaps the major component with red
    for (int mode = 7; mode >= 0; mode--) {
        const int sh = (mode >> 1) ^ 3, r = sh ? 1 << (sh - 1) : 0;
        const int a = (hi[m] + r) >> sh, b0 = a - ((hi[i1] + r) >> sh), b1 = a - ((hi[i2] + r) >> sh);
        const int c = a - ((lo[m] + r) >> sh), d0 = a - b0 - c - ((lo[i1] + r) >> sh), d1 = a - b1 - c - ((lo[i2] + r) >> sh);
        const int dl = 1 << (dbits[mode] - 1);
        if (a >> abits[mode] || b0 < 0 || b1 < 0 || c < 0 || b0 >> bbits[mode] || b1 >> bbits[mode] || c >> cbits[mode] ||
            d0 < -dl || d0 >= dl || d1 < -dl || d1 >= dl)
            continue;
        const int dm = 2 * dl - 1;
#define BIT(x, n) ((x) >> (n) & 1)
        int x0, x1, v4 = d0 & dm, v5 = d1 & dm;
        switch (mode) {
        case 0: x0 = BIT(b0, 6), x1 = BIT(b1, 6); break;
        case 1: x0 = BIT(b0, 6), x1 = BIT(b1, 6), v4 |= BIT(b0, 7) << 6, v5 |= BIT(b1, 7) << 6; break;
        case 2: x0 = BIT(a, 9), x1 = BIT(c, 6); break;
        case 3: x0 = BIT(b0, 6), x1 = BIT(b1, 6), v4 |= BIT(a, 9) << 6, v5 |= BIT(c, 6) << 6; break;
        case 4: x0 = BIT(b0, 6), x1 = BIT(b1, 6), v4 |= BIT(b0, 7) << 6 | BIT(a, 9) << 5, v5 |= BIT(b1, 7) << 6 | BIT(a, 10) << 5; break;
        case 5: x0 = BIT(a, 9), x1 = BIT(a, 10), v4 |= BIT(c, 7) << 6, v5 |= BIT(c, 6) << 6; break;
        case 6: x0 = BIT(b0, 6), x1 = BIT(b1, 6), v4 |= BIT(a, 11) << 6 | BIT(a, 9) << 5, v5 |= BIT(c, 6) << 6 | BIT(a, 10) << 5; break;
        default: x0 = BIT(a, 9), x1 = BIT(a, 10), v4 |= BIT(a, 11) << 6, v5 |= BIT(c, 6) << 6; break;
        }
        v[0] = (uint8_t)a;
        v[1] = (uint8_t)((c & 0x3f) | BIT(a, 8) << 6 | (mode & 1) << 7);
        v[2] = (uint8_t)((b0 & 0x3f) | x0 << 6 | (mode >> 1 & 1) << 7);
        v[3] = (uint8_t)((b1 & 0x3f) | x1 << 6 | (mode >> 2) << 7);
        v[4] = (uint8_t)(v4 | (m & 1) << 7);
        v[5] = (uint8_t)(v5 | (m >> 1) << 7);
#undef BIT
        hi[m] = clamp12(a << sh), hi[i1] = clamp12((a - b0) << sh), hi[i2] = clamp12((a - b1) << sh);
        lo[m] = clamp12((a - c) << sh), lo[i1] = clamp12((a - b0 - c - d0) << sh), lo[i2] = clamp12((a - b1 - c - d1) << sh);
        return;
    }
    // no split holds them: 8 bits of red and green, 7 of blue
    for (int k = 0; k < 2; k++) {
        int *e = k ? hi : lo, r = (e[0] + 8) >> 4, g = (e[1] + 8) >> 4, b = (e[2] + 16) >> 5;
        r = r > 255 ? 255 : r, g = g > 255 ? 255 : g, b = b > 127 ? 127 : b;
        v[k] = (uint8_t)r, v[2 + k] = (uint8_t)g, v[4 + k] = (uint8_t)(b | 0x80);
        e[0] = r << 4, e[1] = g << 4, e[2] = b << 5;
    }
}

void vk_astc_hdr_block(const uint16_t rgb[48], uint8_t out[16]) {
    float p[3][16], mean[3] = {0};
    for (int i = 0; i < 16; i++)
        for (int c = 0; c < 3; c++) p[c][i] = (float)half_lns(rgb[3 * i + c]);
    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < 16; i++) mean[c] += p[c][i];
        mean[c] *= 1.f / 16;
    }
    float rr = 0, gg = 0, bb = 0, rg = 0, rb = 0, gb = 0;
    for (int i = 0; i < 16; i++) {
        const float r = p[0][i] - mean[0], g = p[1][i] - mean[1], b = p[2][i] - mean[2];
        rr += r * r, gg += g * g, bb += b * b, rg += r * g, rb += r * b, gb += g * b;
    }
    // the principal axis, by power iteration from the row of the largest variance
    float ax = rr >= gg && rr >= bb ? rr : gg >= bb ? rg : rb, ay = rr >= gg && rr >= bb ? rg : gg >= bb ? gg : gb,
          az = rr >= gg && rr >= bb ? rb : gg >= bb ? gb : bb;
    for (int k = 0; k < 4; k++) {
        const float x = rr * ax + rg * ay + rb * az, y = rg * ax + gg * ay + gb * az, z = rb * ax + gb * ay + bb * az;
        const float fx = x < 0 ? -x : x, fy = y < 0 ? -y : y, fz = z < 0 ? -z : z, n = fx > fy ? (fx > fz ? fx : fz) : fy > fz ? fy : fz;
        if (!(n > 0)) break;
        ax = x / n, ay = y / n, az = z / n;
    }
    const float len = ax * ax + ay * ay + az * az;
    float t0 = 0, t1 = 0;
    if (len > 0)
        for (int i = 0; i < 16; i++) {
            const float t = ((p[0][i] - mean[0]) * ax + (p[1][i] - mean[1]) * ay + (p[2][i] - mean[2]) * az) / len;
            t0 = t < t0 ? t : t0, t1 = t > t1 ? t : t1;
        }
    int e[2][3];
    const float axis[3] = {ax, ay, az};
    for (int c = 0; c < 3; c++) {
        const float a = (mean[c] + t0 * axis[c]) * (1.f / 16) + .5f, b = (mean[c] + t1 * axis[c]) * (1.f / 16) + .5f;
        e[0][c] = clamp12((int)(a < 0 ? 0 : a)), e[1][c] = clamp12((int)(b < 0 ? 0 : b));
    }
    int m0 = e[0][0] > e[0][1] ? e[0][0] : e[0][1], m1 = e[1][0] > e[1][1] ? e[1][0] : e[1][1];
    m0 = e[0][2] > m0 ? e[0][2] : m0, m1 = e[1][2] > m1 ? e[1][2] : m1;
    int *lo = m0 <= m1 ? e[0] : e[1], *hi = m0 <= m1 ? e[1] : e[0];
    uint8_t v[6];
    endpoints(lo, hi, v);

    float d[3], o[3], dd = 0;
    for (int c = 0; c < 3; c++) o[c] = (float)(lo[c] << 4), d[c] = (float)(hi[c] << 4) - o[c], dd += d[c] * d[c];
    const float s = dd > 0 ? 7.f / dd : 0;
    uint64_t wt = 0;   // 48 bits: the first texel's weight in the lowest three
    for (int i = 0; i < 16; i++) {
        const float t = ((p[0][i] - o[0]) * d[0] + (p[1][i] - o[1]) * d[1] + (p[2][i] - o[2]) * d[2]) * s + .5f;
        const int w = t < 0 ? 0 : t > 7 ? 7 : (int)t;
        wt |= (uint64_t)w << (3 * i);
    }
    // bits 0-10 the block mode (4x4 weights of 8 levels), 11-12 one partition, 13-16 endpoint mode 11, 17-64 v; the
    // weights from bit 127 down
    uint64_t q0 = 0x53ull | 11ull << 13 | (uint64_t)v[0] << 17 | (uint64_t)v[1] << 25 | (uint64_t)v[2] << 33 |
                  (uint64_t)v[3] << 41 | (uint64_t)v[4] << 49 | (uint64_t)(v[5] & 0x7f) << 57;
    uint64_t q1 = v[5] >> 7 | __builtin_bitreverse64(wt);
    memcpy(out, &q0, 8), memcpy(out + 8, &q1, 8);
}
