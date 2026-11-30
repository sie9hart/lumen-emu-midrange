// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Appended to bc_decode.comp by BcDecoder (kept separate to bound the embedded string size).
// BC7 follows bcdec by Sergii Kudlai (MIT / Unlicense), including its partition tables.

#if BC_MODE == 7
// ---- BC7 -------------------------------------------------------------------------------------
// Partition tables: 2 bits of subset per texel (texel t at bits 2t), anchor texels of subsets 1
// and 2 in the low and second byte (subset 0's anchor is texel 0).
const uint bc7_part2[64] = uint[64](0x50505050u, 0x40404040u, 0x54545454u, 0x54505040u, 0x50404000u, 0x55545450u, 0x55545040u, 0x54504000u, 0x50400000u, 0x55555450u, 0x55544000u, 0x54400000u, 0x55555440u, 0x55550000u, 0x55555500u, 0x55000000u, 0x55150100u, 0x00004054u, 0x15010000u, 0x00405054u, 0x00004050u, 0x15050100u, 0x05010000u, 0x40505054u, 0x00404050u, 0x05010100u, 0x14141414u, 0x05141450u, 0x01155440u, 0x00555500u, 0x15014054u, 0x05414150u, 0x44444444u, 0x55005500u, 0x11441144u, 0x05055050u, 0x05500550u, 0x11114444u, 0x41144114u, 0x44111144u, 0x15055054u, 0x01055040u, 0x05041050u, 0x05455150u, 0x14414114u, 0x50050550u, 0x41411414u, 0x00141400u, 0x00041504u, 0x00105410u, 0x10541000u, 0x04150400u, 0x50410514u, 0x41051450u, 0x05415014u, 0x14054150u, 0x41050514u, 0x41505014u, 0x40011554u, 0x54150140u, 0x50505500u, 0x00555050u, 0x15151010u, 0x54540404u);
const uint bc7_part2_anchor[64] = uint[64](0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x0002u, 0x0008u, 0x0002u, 0x0002u, 0x0008u, 0x0008u, 0x000fu, 0x0002u, 0x0008u, 0x0002u, 0x0002u, 0x0008u, 0x0008u, 0x0002u, 0x0002u, 0x000fu, 0x000fu, 0x0006u, 0x0008u, 0x0002u, 0x0008u, 0x000fu, 0x000fu, 0x0002u, 0x0008u, 0x0002u, 0x0002u, 0x0002u, 0x000fu, 0x000fu, 0x0006u, 0x0006u, 0x0002u, 0x0006u, 0x0008u, 0x000fu, 0x000fu, 0x0002u, 0x0002u, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x000fu, 0x0002u, 0x0002u, 0x000fu);
const uint bc7_part3[64] = uint[64](0xaa685050u, 0x6a5a5040u, 0x5a5a4200u, 0x5450a0a8u, 0xa5a50000u, 0xa0a05050u, 0x5555a0a0u, 0x5a5a5050u, 0xaa550000u, 0xaa555500u, 0xaaaa5500u, 0x90909090u, 0x94949494u, 0xa4a4a4a4u, 0xa9a59450u, 0x2a0a4250u, 0xa5945040u, 0x0a425054u, 0xa5a5a500u, 0x55a0a0a0u, 0xa8a85454u, 0x6a6a4040u, 0xa4a45000u, 0x1a1a0500u, 0x0050a4a4u, 0xaaa59090u, 0x14696914u, 0x69691400u, 0xa08585a0u, 0xaa821414u, 0x50a4a450u, 0x6a5a0200u, 0xa9a58000u, 0x5090a0a8u, 0xa8a09050u, 0x24242424u, 0x00aa5500u, 0x24924924u, 0x24499224u, 0x50a50a50u, 0x500aa550u, 0xaaaa4444u, 0x66660000u, 0xa5a0a5a0u, 0x50a050a0u, 0x69286928u, 0x44aaaa44u, 0x66666600u, 0xaa444444u, 0x54a854a8u, 0x95809580u, 0x96969600u, 0xa85454a8u, 0x80959580u, 0xaa141414u, 0x96960000u, 0xaaaa1414u, 0xa05050a0u, 0xa0a5a5a0u, 0x96000000u, 0x40804080u, 0xa9a8a9a8u, 0xaaaaaa44u, 0x2a4a5254u);
const uint bc7_part3_anchor[64] = uint[64](0x0f03u, 0x0803u, 0x080fu, 0x030fu, 0x0f08u, 0x0f03u, 0x030fu, 0x080fu, 0x0f08u, 0x0f08u, 0x0f06u, 0x0f06u, 0x0f06u, 0x0f05u, 0x0f03u, 0x0803u, 0x0f03u, 0x0803u, 0x0f08u, 0x030fu, 0x0f03u, 0x0803u, 0x0f06u, 0x080au, 0x0305u, 0x0f08u, 0x0608u, 0x0a06u, 0x0f08u, 0x0f05u, 0x0a0fu, 0x080fu, 0x0f08u, 0x030fu, 0x0f03u, 0x0a05u, 0x0a06u, 0x080au, 0x0908u, 0x0a0fu, 0x060fu, 0x0f03u, 0x080fu, 0x0f05u, 0x030fu, 0x060fu, 0x060fu, 0x080fu, 0x0f03u, 0x030fu, 0x0f05u, 0x0f05u, 0x0f05u, 0x0f08u, 0x0f05u, 0x0f0au, 0x0f05u, 0x0f0au, 0x0f08u, 0x0f0du, 0x030fu, 0x0f0cu, 0x0f03u, 0x0803u);

const uint bc7_weight2[4] = uint[4](0u, 21u, 43u, 64u);
const uint bc7_weight3[8] = uint[8](0u, 9u, 18u, 27u, 37u, 46u, 55u, 64u);
const uint bc7_weight4[16] =
    uint[16](0u, 4u, 9u, 13u, 17u, 21u, 26u, 30u, 34u, 38u, 43u, 47u, 51u, 55u, 60u, 64u);
const uint bc7_rgb_bits[8] = uint[8](4u, 6u, 5u, 7u, 5u, 7u, 7u, 5u);
const uint bc7_alpha_bits[8] = uint[8](0u, 0u, 0u, 0u, 6u, 8u, 7u, 5u);

uint bc7_bits[5];
uint bc7_pos;

uint bc7_read(uint n) {
    if (n == 0u) {
        return 0u;
    }
    const uint w = bc7_pos >> 5u;
    const uint b = bc7_pos & 31u;
    uint v = bc7_bits[w] >> b;
    if (b + n > 32u) {
        v |= bc7_bits[w + 1u] << (32u - b);
    }
    bc7_pos += n;
    return v & ((1u << n) - 1u);
}

uint bc7_weight(uint bits, uint index) {
    if (bits == 2u) {
        return bc7_weight2[index];
    }
    if (bits == 3u) {
        return bc7_weight3[index];
    }
    return bc7_weight4[index];
}

uvec4 bc7_interpolate(uvec4 a, uvec4 b, uint weight) {
    return (a * (64u - weight) + b * weight + 32u) >> 6u;
}

void decode_bc7(uint w0, uint w1, uint w2, uint w3, out vec4 texels[16]) {
    bc7_bits = uint[5](w0, w1, w2, w3, 0u);
    bc7_pos = 0u;

    uint mode = 0u;
    while (mode < 8u && bc7_read(1u) == 0u) {
        ++mode;
    }
    if (mode >= 8u) {
        for (uint t = 0u; t < 16u; ++t) {
            texels[t] = vec4(0.0);
        }
        return;
    }

    uint partition_id = 0u;
    uint num_subsets = 1u;
    uint rotation = 0u;
    uint index_selection = 0u;
    if (mode == 0u || mode == 1u || mode == 2u || mode == 3u || mode == 7u) {
        num_subsets = (mode == 0u || mode == 2u) ? 3u : 2u;
        partition_id = bc7_read(mode == 0u ? 4u : 6u);
    }
    const uint num_endpoints = num_subsets * 2u;
    if (mode == 4u || mode == 5u) {
        rotation = bc7_read(2u);
        if (mode == 4u) {
            index_selection = bc7_read(1u);
        }
    }

    uvec4 ep[6];
    for (uint i = 0u; i < 6u; ++i) {
        ep[i] = uvec4(0u);
    }
    for (uint c = 0u; c < 3u; ++c) {
        for (uint j = 0u; j < num_endpoints; ++j) {
            ep[j][c] = bc7_read(bc7_rgb_bits[mode]);
        }
    }
    if (bc7_alpha_bits[mode] > 0u) {
        for (uint j = 0u; j < num_endpoints; ++j) {
            ep[j][3] = bc7_read(bc7_alpha_bits[mode]);
        }
    }

    // P-bits: modes 0, 1, 3, 6, 7 (0b11001011); mode 1 shares one per subset.
    const bool has_pbits = ((0xCBu >> mode) & 1u) == 1u;
    if (has_pbits) {
        for (uint i = 0u; i < num_endpoints; ++i) {
            ep[i] <<= 1u;
        }
        if (mode == 1u) {
            const uint p0 = bc7_read(1u);
            const uint p1 = bc7_read(1u);
            for (uint k = 0u; k < 3u; ++k) {
                ep[0][k] |= p0;
                ep[1][k] |= p0;
                ep[2][k] |= p1;
                ep[3][k] |= p1;
            }
        } else {
            for (uint i = 0u; i < num_endpoints; ++i) {
                ep[i] |= uvec4(bc7_read(1u));
            }
        }
    }

    const uint pbit = has_pbits ? 1u : 0u;
    for (uint i = 0u; i < num_endpoints; ++i) {
        const uint cb = bc7_rgb_bits[mode] + pbit;
        for (uint k = 0u; k < 3u; ++k) {
            ep[i][k] = ep[i][k] << (8u - cb);
            ep[i][k] |= ep[i][k] >> cb;
        }
        const uint ab = bc7_alpha_bits[mode] + pbit;
        if (bc7_alpha_bits[mode] == 0u) {
            ep[i][3] = 255u;
        } else {
            ep[i][3] = ep[i][3] << (8u - ab);
            ep[i][3] |= ep[i][3] >> ab;
        }
    }

    const uint index_bits = (mode == 0u || mode == 1u) ? 3u : ((mode == 6u) ? 4u : 2u);
    const uint index_bits2 = (mode == 4u) ? 3u : ((mode == 5u) ? 2u : 0u);

    uint subsets = 0u;
    uint anchors = 0u;
    if (num_subsets == 2u) {
        subsets = bc7_part2[partition_id];
        anchors = bc7_part2_anchor[partition_id];
    } else if (num_subsets == 3u) {
        subsets = bc7_part3[partition_id];
        anchors = bc7_part3_anchor[partition_id];
    }

    // Pass 1: primary indices (the anchor texel of each subset has one bit less).
    uint indices[16];
    for (uint t = 0u; t < 16u; ++t) {
        const uint subset = (subsets >> (2u * t)) & 3u;
        const uint anchor = subset == 0u ? 0u : (subset == 1u ? (anchors & 0xFFu) : (anchors >> 8u));
        indices[t] = bc7_read(t == anchor ? index_bits - 1u : index_bits);
    }

    // Pass 2: secondary indices (modes 4 and 5), interpolation, rotation.
    for (uint t = 0u; t < 16u; ++t) {
        const uint subset = (subsets >> (2u * t)) & 3u;
        const uvec4 e0 = ep[subset * 2u];
        const uvec4 e1 = ep[subset * 2u + 1u];
        uvec4 color;
        if (index_bits2 == 0u) {
            color = bc7_interpolate(e0, e1, bc7_weight(index_bits, indices[t]));
        } else {
            const uint index2 = bc7_read(t == 0u ? index_bits2 - 1u : index_bits2);
            const uvec4 primary = bc7_interpolate(e0, e1, bc7_weight(index_bits, indices[t]));
            const uvec4 secondary = bc7_interpolate(e0, e1, bc7_weight(index_bits2, index2));
            if (index_selection == 0u) {
                color = uvec4(primary.rgb, secondary.a);
            } else {
                color = uvec4(secondary.rgb, primary.a);
            }
        }
        if (rotation == 1u) {
            color = color.agbr;
        } else if (rotation == 2u) {
            color = color.rabg;
        } else if (rotation == 3u) {
            color = color.rgab;
        }
        texels[t] = vec4(color) / 255.0;
    }
}
#endif
