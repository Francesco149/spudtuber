// bcn.c - decoders for BC1, BC3, BC4 and BC7 blocks. The GPU reads these formats itself; they are decoded here only
// where the pixels must change (normal maps, sphere maps) or be looked at.
#include "unity_import.h"

static void rgb565(unsigned c, int o[3]) {
    int r = (int)(c >> 11), g = (int)(c >> 5 & 63), b = (int)(c & 31);
    o[0] = r << 3 | r >> 2; o[1] = g << 2 | g >> 4; o[2] = b << 3 | b >> 2;
}
void bc1_decode(const uint8_t* b, uint8_t out[64], bool opaque) {
    unsigned c0 = (unsigned)(b[0] | b[1] << 8), c1 = (unsigned)(b[2] | b[3] << 8);
    int p[4][4] = {{0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}};
    rgb565(c0, p[0]);
    rgb565(c1, p[1]);
    for (int k = 0; k < 3; k++) {
        if (c0 > c1 || opaque) { p[2][k] = (2 * p[0][k] + p[1][k]) / 3; p[3][k] = (p[0][k] + 2 * p[1][k]) / 3; }
        else p[2][k] = (p[0][k] + p[1][k]) / 2;
    }
    if (c0 <= c1 && !opaque) p[3][3] = 0;
    for (int i = 0; i < 16; i++) { const int* q = p[b[4 + i / 4] >> (i % 4 * 2) & 3]; for (int k = 0; k < 4; k++) out[i * 4 + k] = (uint8_t)q[k]; }
}
void bc4_decode(const uint8_t* b, uint8_t out[64], int channel) {
    int a[8] = {b[0], b[1]};
    for (int i = 1; i < 7; i++) a[i + 1] = b[0] > b[1] ? ((7 - i) * b[0] + i * b[1]) / 7 : i < 5 ? ((5 - i) * b[0] + i * b[1]) / 5 : i == 5 ? 0 : 255;
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i * 4 + channel] = (uint8_t)a[bits >> (3 * i) & 7];
}
void bc3_decode(const uint8_t* b, uint8_t out[64]) {
    bc1_decode(b + 8, out, true);
    bc4_decode(b, out, 3);
}

// ---- BC7 --------------------------------------------------------------------------------------------
// Which of 2 or 3 groups each pixel belongs to, 2 bits per pixel, pixel 0 lowest (tables of the format).
static const uint32_t PART2[64] = {
    0x50505050, 0x40404040, 0x54545454, 0x54505040, 0x50404000, 0x55545450, 0x55545040, 0x54504000, 0x50400000, 0x55555450, 0x55544000, 0x54400000, 0x55555440,
    0x55550000, 0x55555500, 0x55000000, 0x55150100, 0x00004054, 0x15010000, 0x00405054, 0x00004050, 0x15050100, 0x05010000, 0x40505054, 0x00404050, 0x05010100,
    0x14141414, 0x05141450, 0x01155440, 0x00555500, 0x15014054, 0x05414150, 0x44444444, 0x55005500, 0x11441144, 0x05055050, 0x05500550, 0x11114444, 0x41144114,
    0x44111144, 0x15055054, 0x01055040, 0x05041050, 0x05455150, 0x14414114, 0x50050550, 0x41411414, 0x00141400, 0x00041504, 0x00105410, 0x10541000, 0x04150400,
    0x50410514, 0x41051450, 0x05415014, 0x14054150, 0x41050514, 0x41505014, 0x40011554, 0x54150140, 0x50505500, 0x00555050, 0x15151010, 0x54540404};
static const uint32_t PART3[64] = {
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494,
    0xA4A4A4A4, 0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500, 0x0050A4A4, 0xAAA59090,
    0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200, 0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224,
    0x50A50A50, 0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600, 0xAA444444, 0x54A854A8, 0x95809580, 0x96969600,
    0xA85454A8, 0x80959580, 0xAA141414, 0x96960000, 0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
// The pixel of groups 1 and 2 whose index has its top bit left out.
static const uint8_t ANCHOR2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
                                    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
static const uint8_t ANCHOR3A[64] = {3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
                                     8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
static const uint8_t ANCHOR3B[64] = {15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
                                     15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};
static const uint8_t W2[4] = {0, 21, 43, 64}, W3[8] = {0, 9, 18, 27, 37, 46, 55, 64}, W4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
typedef struct Mode { uint8_t groups, part, rot, sel, rgb, alpha, pbit, shared, idx, idx2; } Mode;
static const Mode MODES[8] = {{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
                              {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};

static unsigned get(const uint8_t* b, int* at, int n) {
    unsigned v = 0;
    for (int i = 0; i < n; i++, ++*at) v |= (unsigned)(b[*at >> 3] >> (*at & 7) & 1) << i;
    return v;
}
static int weight(int bits, unsigned i) { return bits == 2 ? W2[i] : bits == 3 ? W3[i] : W4[i]; }
void bc7_decode(const uint8_t* b, uint8_t out[64]) {
    int m = 0, at;
    while (m < 8 && !(b[0] >> m & 1)) m++;
    if (m == 8) { memset(out, 0, 64); return; }
    const Mode* k = &MODES[m];
    at = m + 1;
    int groups = k->groups, part = (int)get(b, &at, k->part), rot = (int)get(b, &at, k->rot), sel = (int)get(b, &at, k->sel);
    int e[6][4], idx[2][16];
    for (int c = 0; c < 4; c++) for (int i = 0; i < groups * 2; i++) e[i][c] = c < 3 ? (int)get(b, &at, k->rgb) : k->alpha ? (int)get(b, &at, k->alpha) : 255;
    int cb = k->rgb, ab = k->alpha;
    if (k->pbit || k->shared) {
        for (int i = 0; i < groups * 2; i++) {
            if (k->shared && (i & 1)) continue;
            int p = (int)get(b, &at, 1);
            for (int j = i; j <= i + k->shared; j++) for (int c = 0; c < (ab ? 4 : 3); c++) e[j][c] = e[j][c] << 1 | p;
        }
        cb++;
        if (ab) ab++;
    }
    for (int i = 0; i < groups * 2; i++) for (int c = 0; c < (ab ? 4 : 3); c++) {
        int n = c < 3 ? cb : ab, v = e[i][c] << (8 - n);
        e[i][c] = v | v >> n;
    }
    uint32_t map = groups == 1 ? 0 : groups == 2 ? PART2[part] : PART3[part];
    for (int s = 0; s < (k->idx2 ? 2 : 1); s++) for (int i = 0; i < 16; i++) {
        bool anchor = i == 0 || (groups == 2 && i == ANCHOR2[part]) || (groups == 3 && (i == ANCHOR3A[part] || i == ANCHOR3B[part]));
        idx[s][i] = (int)get(b, &at, (s ? k->idx2 : k->idx) - anchor);
    }
    for (int i = 0; i < 16; i++) {
        int g = (int)(map >> (2 * i) & 3), wc = weight(k->idx, (unsigned)idx[0][i]), wa = k->idx2 ? weight(k->idx2, (unsigned)idx[1][i]) : wc;
        if (sel) { int t = wc; wc = wa; wa = t; }
        uint8_t* q = out + i * 4;
        for (int c = 0; c < 4; c++) { int w = c < 3 ? wc : wa; q[c] = (uint8_t)(((64 - w) * e[g * 2][c] + w * e[g * 2 + 1][c] + 32) >> 6); }
        if (rot) { uint8_t t = q[3]; q[3] = q[rot - 1]; q[rot - 1] = t; }
    }
}
