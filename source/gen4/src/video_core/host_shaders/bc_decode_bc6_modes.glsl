// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Appended after bc_decode_bc6.glsl by BcDecoder: the rest of the BC6H decoder.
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
Bc6Interp bc6_mode3(uvec4 p, int t) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10), extract_bits(p, 15, 10), extract_bits(p, 25, 10));
    ivec3 ep1 = ivec3(extract_bits(p, 35, 10), extract_bits(p, 45, 10), extract_bits(p, 55, 10));
    return Bc6Interp(bc6_unquantize(ep0, 10), bc6_unquantize(ep1, 10), bc6_weight_1region(p, t));
}

Bc6Interp bc6_mode6(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10) | (extract_bits(p, 39, 1) << 10),
                      extract_bits(p, 15, 10) | (extract_bits(p, 50, 1) << 10),
                      extract_bits(p, 25, 10) | (extract_bits(p, 59, 1) << 10));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 4);
        int g2 = extract_bits(p, 41, 4) | (extract_bits_sign(p, 75, 1) << 4);
        int b2 = extract_bits_sign(p, 61, 4);
        int r3 = extract_bits_sign(p, 71, 4);
        int g3 = extract_bits(p, 51, 4) | (extract_bits_sign(p, 40, 1) << 4);
        int b3 = extract_bits(p, 69, 1) | (extract_bits(p, 60, 1) << 1) |
                 (extract_bits(p, 70, 1) << 2) | (extract_bits_sign(p, 76, 1) << 3);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 4), extract_bits_sign(p, 45, 5),
                    extract_bits_sign(p, 55, 4)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 11), bc6_unquantize(ep1, 11),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode7(uvec4 p, int t) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10) | (extract_bits(p, 44, 1) << 10),
                      extract_bits(p, 15, 10) | (extract_bits(p, 54, 1) << 10),
                      extract_bits(p, 25, 10) | (extract_bits(p, 64, 1) << 10));
    ivec3 ep1 = ivec3(extract_bits_sign(p, 35, 9), extract_bits_sign(p, 45, 9),
                      extract_bits_sign(p, 55, 9)) + ep0;
    return Bc6Interp(bc6_unquantize(ep0, 11), bc6_unquantize(ep1, 11), bc6_weight_1region(p, t));
}

Bc6Interp bc6_mode10(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10) | (extract_bits(p, 39, 1) << 10),
                      extract_bits(p, 15, 10) | (extract_bits(p, 49, 1) << 10),
                      extract_bits(p, 25, 10) | (extract_bits(p, 60, 1) << 10));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 4);
        int g2 = extract_bits_sign(p, 41, 4);
        int b2 = extract_bits(p, 61, 4) | (extract_bits_sign(p, 40, 1) << 4);
        int r3 = extract_bits_sign(p, 71, 4);
        int g3 = extract_bits_sign(p, 51, 4);
        int b3 = extract_bits(p, 50, 1) | (extract_bits(p, 69, 2) << 1) |
                 (extract_bits(p, 76, 1) << 3) | (extract_bits_sign(p, 75, 1) << 4);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 4), extract_bits_sign(p, 45, 4),
                    extract_bits_sign(p, 55, 5)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 11), bc6_unquantize(ep1, 11),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode11(uvec4 p, int t) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10) | (extract_bits_reverse(p, 43, 2) << 10),
                      extract_bits(p, 15, 10) | (extract_bits_reverse(p, 53, 2) << 10),
                      extract_bits(p, 25, 10) | (extract_bits_reverse(p, 63, 2) << 10));
    ivec3 ep1 = ivec3(extract_bits_sign(p, 35, 8), extract_bits_sign(p, 45, 8),
                      extract_bits_sign(p, 55, 8)) + ep0;
    return Bc6Interp(bc6_unquantize(ep0, 12), bc6_unquantize(ep1, 12), bc6_weight_1region(p, t));
}

Bc6Interp bc6_mode14(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 9), extract_bits(p, 15, 9), extract_bits(p, 25, 9));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 5);
        int g2 = extract_bits(p, 41, 4) | (extract_bits_sign(p, 24, 1) << 4);
        int b2 = extract_bits(p, 61, 4) | (extract_bits_sign(p, 14, 1) << 4);
        int r3 = extract_bits_sign(p, 71, 5);
        int g3 = extract_bits(p, 51, 4) | (extract_bits_sign(p, 40, 1) << 4);
        int b3 = extract_bits(p, 50, 1) | (extract_bits(p, 60, 1) << 1) |
                 (extract_bits(p, 70, 1) << 2) | (extract_bits(p, 76, 1) << 3) |
                 (extract_bits_sign(p, 34, 1) << 4);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 5), extract_bits_sign(p, 45, 5),
                    extract_bits_sign(p, 55, 5)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 9), bc6_unquantize(ep1, 9),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode15(uvec4 p, int t) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 10) | (extract_bits_reverse(p, 39, 6) << 10),
                      extract_bits(p, 15, 10) | (extract_bits_reverse(p, 49, 6) << 10),
                      extract_bits(p, 25, 10) | (extract_bits_reverse(p, 59, 6) << 10));
    ivec3 ep1 = ivec3(extract_bits_sign(p, 35, 4), extract_bits_sign(p, 45, 4),
                      extract_bits_sign(p, 55, 4)) + ep0;
    return Bc6Interp(bc6_unquantize(ep0, 16), bc6_unquantize(ep1, 16), bc6_weight_1region(p, t));
}

Bc6Interp bc6_mode18(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 8), extract_bits(p, 15, 8), extract_bits(p, 25, 8));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 6);
        int g2 = extract_bits(p, 41, 4) | (extract_bits_sign(p, 24, 1) << 4);
        int b2 = extract_bits(p, 61, 4) | (extract_bits_sign(p, 14, 1) << 4);
        int r3 = extract_bits_sign(p, 71, 6);
        int g3 = extract_bits(p, 51, 4) | (extract_bits_sign(p, 13, 1) << 4);
        int b3 = extract_bits(p, 50, 1) | (extract_bits(p, 60, 1) << 1) |
                 (extract_bits(p, 23, 1) << 2) | (extract_bits_sign(p, 33, 2) << 3);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 6), extract_bits_sign(p, 45, 5),
                    extract_bits_sign(p, 55, 5)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 8), bc6_unquantize(ep1, 8),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode22(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 8), extract_bits(p, 15, 8), extract_bits(p, 25, 8));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 5);
        int g2 = extract_bits(p, 41, 4) | (extract_bits(p, 24, 1) << 4) |
                 (extract_bits_sign(p, 23, 1) << 5);
        int b2 = extract_bits(p, 61, 4) | (extract_bits_sign(p, 14, 1) << 4);
        int r3 = extract_bits_sign(p, 71, 5);
        int g3 = extract_bits(p, 51, 4) | (extract_bits(p, 40, 1) << 4) |
                 (extract_bits_sign(p, 33, 1) << 5);
        int b3 = extract_bits(p, 13, 1) | (extract_bits(p, 60, 1) << 1) |
                 (extract_bits(p, 70, 1) << 2) | (extract_bits(p, 76, 1) << 3) |
                 (extract_bits_sign(p, 34, 1) << 4);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 5), extract_bits_sign(p, 45, 6),
                    extract_bits_sign(p, 55, 5)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 8), bc6_unquantize(ep1, 8),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode26(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0 = ivec3(extract_bits(p, 5, 8), extract_bits(p, 15, 8), extract_bits(p, 25, 8));
    ivec3 ep1;
    if (part != 0) {
        int r2 = extract_bits_sign(p, 65, 5);
        int g2 = extract_bits(p, 41, 4) | (extract_bits_sign(p, 24, 1) << 4);
        int b2 = extract_bits(p, 61, 4) | (extract_bits(p, 14, 1) << 4) |
                 (extract_bits_sign(p, 23, 1) << 5);
        int r3 = extract_bits_sign(p, 71, 5);
        int g3 = extract_bits(p, 51, 4) | (extract_bits_sign(p, 40, 1) << 4);
        int b3 = extract_bits(p, 50, 1) | (extract_bits(p, 13, 1) << 1) |
                 (extract_bits(p, 70, 1) << 2) | (extract_bits(p, 76, 1) << 3) |
                 (extract_bits(p, 34, 1) << 4) | (extract_bits_sign(p, 33, 1) << 5);
        ep1 = ivec3(r3, g3, b3) + ep0;
        ep0 += ivec3(r2, g2, b2);
    } else {
        ep1 = ivec3(extract_bits_sign(p, 35, 5), extract_bits_sign(p, 45, 5),
                    extract_bits_sign(p, 55, 6)) + ep0;
    }
    return Bc6Interp(bc6_unquantize(ep0, 8), bc6_unquantize(ep1, 8),
                     bc6_weight_2region(p, t, anchor));
}

Bc6Interp bc6_mode30(uvec4 p, int t, int part, int anchor) {
    ivec3 ep0, ep1;
    if (part != 0) {
        int r2 = extract_bits(p, 65, 6);
        int g2 = extract_bits(p, 41, 4) | (extract_bits(p, 24, 1) << 4) |
                 (extract_bits(p, 21, 1) << 5);
        int b2 = extract_bits(p, 61, 4) | (extract_bits(p, 14, 1) << 4) |
                 (extract_bits(p, 22, 1) << 5);
        int r3 = extract_bits(p, 71, 6);
        int g3 = extract_bits(p, 51, 4) | (extract_bits(p, 11, 1) << 4) |
                 (extract_bits(p, 31, 1) << 5);
        int b3 = extract_bits(p, 12, 2) | (extract_bits(p, 23, 1) << 2) |
                 (extract_bits(p, 32, 1) << 3) | (extract_bits(p, 34, 1) << 4) |
                 (extract_bits(p, 33, 1) << 5);
        ep0 = ivec3(r2, g2, b2);
        ep1 = ivec3(r3, g3, b3);
    } else {
        ep0 = ivec3(extract_bits(p, 5, 6), extract_bits(p, 15, 6), extract_bits(p, 25, 6));
        ep1 = ivec3(extract_bits(p, 35, 6), extract_bits(p, 45, 6), extract_bits(p, 55, 6));
    }
    return Bc6Interp(bc6_unquantize(ep0, 6), bc6_unquantize(ep1, 6),
                     bc6_weight_2region(p, t, anchor));
}

// Texel `t` (row-major in the 4x4 block) as the half-float bit patterns of R, G, B.
uint bc6_finish(int v) {
    if (BC6_SIGNED) {
        if (v < 0) {
            const int h = 0x8000 | (((-v) * 31) >> 5);
            return h == 0x8000 ? 0u : uint(h); // no -0.0
        }
        return uint((v * 31) >> 5);
    }
    return uint((v * 31) >> 6);
}

uvec3 bc6_decode_texel(uvec4 p, int t) {
    bc6_words = uint[5](p.x, p.y, p.z, p.w, 0u);
    const int mode = extract_bits(p, 0, 5);
    const int part_index = extract_bits(p, 77, 5);
    const int part = (bc6_partition2[part_index] >> t) & 1;
    const int anchor = bc6_anchor2[part_index];

    Bc6Interp interp;
    if ((mode & 2) == 0) {
        interp = (mode & 1) != 0 ? bc6_mode1(p, t, part, anchor) : bc6_mode0(p, t, part, anchor);
    } else {
        switch (mode) {
        case 2: interp = bc6_mode2(p, t, part, anchor); break;
        case 3: interp = bc6_mode3(p, t); break;
        case 6: interp = bc6_mode6(p, t, part, anchor); break;
        case 7: interp = bc6_mode7(p, t); break;
        case 10: interp = bc6_mode10(p, t, part, anchor); break;
        case 11: interp = bc6_mode11(p, t); break;
        case 14: interp = bc6_mode14(p, t, part, anchor); break;
        case 15: interp = bc6_mode15(p, t); break;
        case 18: interp = bc6_mode18(p, t, part, anchor); break;
        case 22: interp = bc6_mode22(p, t, part, anchor); break;
        case 26: interp = bc6_mode26(p, t, part, anchor); break;
        case 30: interp = bc6_mode30(p, t, part, anchor); break;
        default: interp = Bc6Interp(ivec3(0), ivec3(0), 0); break; // reserved modes decode to 0
        }
    }

    const int w = interp.weight;
    const int r = ((64 - w) * interp.ep0.x + w * interp.ep1.x + 32) >> 6;
    const int g = ((64 - w) * interp.ep0.y + w * interp.ep1.y + 32) >> 6;
    const int b = ((64 - w) * interp.ep0.z + w * interp.ep1.z + 32) >> 6;
    // Squeeze the 16-bit interpolation into the half-float range.
    return uvec3(bc6_finish(r), bc6_finish(g), bc6_finish(b)) & 0xFFFFu;
}
#endif
