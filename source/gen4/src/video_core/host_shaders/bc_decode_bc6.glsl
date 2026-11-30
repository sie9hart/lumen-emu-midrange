// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Appended to bc_decode.comp by BcDecoder (kept separate to bound the embedded string size).
// BC6H is adapted from Granite (assets/shaders/decode/bc6.comp and bitextract.h):
//   Copyright (c) 2020-2026 Hans-Kristian Arntzen
//   SPDX-License-Identifier: MIT
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software
//   and associated documentation files (the "Software"), to deal in the Software without
//   restriction, including without limitation the rights to use, copy, modify, merge, publish,
//   distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
//   Software is furnished to do so, subject to the following conditions: The above copyright
//   notice and this permission notice shall be included in all copies or substantial portions of
//   the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
//   PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
//   LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
//   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//   DEALINGS IN THE SOFTWARE.

#if BC_MODE == 6
// ---- BC6H (Granite) --------------------------------------------------------------------------
// The block is the 128-bit `payload` (w0 = bits 0..31). Each texel is decoded on its own: the
// endpoints are re-read per texel, which costs nothing that matters for a one-time upload.
#define BC6_SIGNED (IS_SIGNED != 0)

// The bit readers use plain shifts on a uint array, like the BC7 decoder. Granite's
// originals (bitfieldExtract, dynamic indexing into a uvec4, bitfieldReverse, mix on bvec3) are
// bit-exact on the CPU but decoded 144 of 256 random blocks wrongly on the PowerVR B-Series
// compiler (driver 1.15 build 6133110); this form keeps the same arithmetic. `payload` is kept
// in the signatures so the mode decoders stay as in Granite; bc6_decode_texel loads bc6_words.
uint bc6_words[5];

uint bc6_read(int offset, int bits) {
    const uint shift = uint(offset & 31);
    const int word = offset >> 5;
    uint v = bc6_words[word] >> shift;
    if (shift != 0u && shift + uint(bits) > 32u) {
        v |= bc6_words[word + 1] << (32u - shift);
    }
    return bits >= 32 ? v : (v & ((1u << uint(bits)) - 1u));
}

int extract_bits(uvec4 payload, int offset, int bits) {
    return bits <= 0 ? 0 : int(bc6_read(offset, bits));
}

int extract_bits_sign(uvec4 payload, int offset, int bits) {
    if (bits <= 0) {
        return 0;
    }
    const uint v = bc6_read(offset, bits);
    const uint sign = 1u << uint(bits - 1);
    return (v & sign) != 0u ? int(v) - int(sign << 1u) : int(v);
}

int extract_bits_reverse(uvec4 payload, int offset, int bits) {
    const uint v = bc6_read(offset, bits);
    uint r = 0u;
    for (int i = 0; i < bits; ++i) {
        r |= ((v >> uint(i)) & 1u) << uint(bits - 1 - i);
    }
    return int(r);
}

const int bc6_weight3[8] = int[](0, 9, 18, 27, 37, 46, 55, 64);
const int bc6_weight4[16] = int[](0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64);

// One line on purpose: no backslash continuations, which depend on the checkout line endings.
#define P2(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p) (((a) << 0) | ((b) << 1) | ((c) << 2) | ((d) << 3) | ((e) << 4) | ((f) << 5) | ((g) << 6) | ((h) << 7) | ((i) << 8) | ((j) << 9) | ((k) << 10) | ((l) << 11) | ((m) << 12) | ((n) << 13) | ((o) << 14) | ((p) << 15))

const int bc6_partition2[32] = int[](
    P2(0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1), P2(0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1),
    P2(0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1), P2(0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1), P2(0, 0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1), P2(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1), P2(0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1), P2(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1),
    P2(0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1), P2(0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1), P2(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1), P2(0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0), P2(0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0),
    P2(0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0), P2(0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0), P2(0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1),
    P2(0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0), P2(0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0),
    P2(0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0), P2(0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0),
    P2(0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0), P2(0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0),
    P2(0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0), P2(0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0));

const int bc6_anchor2[32] = int[](15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
                                  15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2);

struct Bc6Interp {
    ivec3 ep0, ep1;
    int weight;
};

// One channel; the endpoint wraps to `bits` first (the delta modes may overflow).
int bc6_unquantize1(int ep, int bits) {
    const uint mask = bits >= 32 ? 0xFFFFFFFFu : ((1u << uint(bits)) - 1u);
    const uint raw = uint(ep) & mask;
    if (BC6_SIGNED) {
        const uint sign = 1u << uint(bits - 1);
        const int v = (raw & sign) != 0u ? int(raw) - int(sign << 1u) : int(raw);
        if (bits >= 16) {
            return v;
        }
        const bool negative = v < 0;
        const int magnitude = negative ? -v : v;
        int unq;
        if (v == 0) {
            unq = 0;
        } else if (magnitude >= (1 << (bits - 1)) - 1) {
            unq = 0x7fff;
        } else {
            unq = ((magnitude << 15) + 0x4000) >> (bits - 1);
        }
        return negative ? -unq : unq;
    }
    const int v = int(raw);
    if (bits >= 15) {
        return v;
    }
    if (v == 0) {
        return 0;
    }
    if (v == (1 << bits) - 1) {
        return 0xffff;
    }
    return ((v << 15) + 0x4000) >> (bits - 1);
}

ivec3 bc6_unquantize(ivec3 ep, int bits) {
    return ivec3(bc6_unquantize1(ep.x, bits), bc6_unquantize1(ep.y, bits),
                 bc6_unquantize1(ep.z, bits));
}

// Index weights: two-region modes have 3-bit indices from bit 82, one-region modes 4-bit from 65;
// the anchor texels carry one bit less.
int bc6_weight_2region(uvec4 payload, int t, int anchor) {
    int index = extract_bits(payload, max(81 + t * 3 - int(t > anchor), 82),
                             (t == 0 || t == anchor) ? 2 : 3);
    return bc6_weight3[index];
}

int bc6_weight_1region(uvec4 payload, int t) {
    return bc6_weight4[extract_bits(payload, max(64 + t * 4, 65), t == 0 ? 3 : 4)];
}

Bc6Interp bc6_mode0(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10), extract_bits(p, 15, 10), extract_bits(p, 25, 10));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 5);
        int g2 = extract_bits(p, 41, 4) | (extract_bits_sign(p, 2, 1) << 4);
        int b2 = extract_bits(p, 61, 4) | (extract_bits_sign(p, 3, 1) << 4);
        int r3 = extract_bits_sign(p, 71, 5);
        int g3 = extract_bits(p, 51, 4) | (extract_bits_sign(p, 40, 1) << 4);
        int b3 = extract_bits(p, 50, 1) | (extract_bits(p, 60, 1) << 1) |
                 (extract_bits(p, 70, 1) << 2) | (extract_bits(p, 76, 1) << 3) |
                 (extract_bits_sign(p, 4, 1) << 4);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 5), extract_bits_sign(p, 45, 5),
                    extract_bits_sign(p, 55, 5)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 10), bc6_unquantize(ep1, 10),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode1(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 7), extract_bits(p, 15, 7), extract_bits(p, 25, 7));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 6);
        int g2 = extract_bits(p, 41, 4) | (extract_bits(p, 24, 1) << 4) |
                 (extract_bits_sign(p, 2, 1) << 5);
        int b2 = extract_bits(p, 61, 4) | (extract_bits(p, 14, 1) << 4) |
                 (extract_bits_sign(p, 22, 1) << 5);
        int r3 = extract_bits_sign(p, 71, 6);
        int g3 = extract_bits(p, 51, 4) | (extract_bits_sign(p, 3, 2) << 4);
        int b3 = extract_bits(p, 12, 2) | (extract_bits(p, 23, 1) << 2) |
                 (extract_bits(p, 32, 1) << 3) | (extract_bits(p, 34, 1) << 4) |
                 (extract_bits_sign(p, 33, 1) << 5);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 6), extract_bits_sign(p, 45, 6),
                    extract_bits_sign(p, 55, 6)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 7), bc6_unquantize(ep1, 7),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode2(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10) | (extract_bits(p, 40, 1) << 10),
                      extract_bits(p, 15, 10) | (extract_bits(p, 49, 1) << 10),
                      extract_bits(p, 25, 10) | (extract_bits(p, 59, 1) << 10));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 5);
        int g2 = extract_bits_sign(p, 41, 4);
        int b2 = extract_bits_sign(p, 61, 4);
        int r3 = extract_bits_sign(p, 71, 5);
        int g3 = extract_bits_sign(p, 51, 4);
        int b3 = extract_bits(p, 50, 1) | (extract_bits(p, 60, 1) << 1) |
                 (extract_bits(p, 70, 1) << 2) | (extract_bits_sign(p, 76, 1) << 3);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 5), extract_bits_sign(p, 45, 4),
                    extract_bits_sign(p, 55, 4)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 11), bc6_unquantize(ep1, 11),
                     bc6_weight_2region(p, t, anchor));
}
#endif
