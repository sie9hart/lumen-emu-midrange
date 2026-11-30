// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "video_core/renderer_vulkan/vk_common.h"

// BCn textures on a device that cannot sample BC formats (no textureCompressionBC, as on the
// PowerVR B-Series). The texture cache keeps the guest format in ImageInfo::pixel_format; the
// VkImage and its views use the uncompressed twin below and BcDecoder fills them from the
// detiled block data. See Instance::NeedsBcDecode.
namespace VideoCore::BcFormats {

enum class Kind : u32 {
    None = 0,
    Bc1,
    Bc2,
    Bc3,
    Bc4Unorm,
    Bc4Snorm,
    Bc5Unorm,
    Bc5Snorm,
    Bc6H,
    Bc7,
};

constexpr Kind KindOf(vk::Format format) noexcept {
    switch (format) {
    case vk::Format::eBc1RgbUnormBlock:
    case vk::Format::eBc1RgbSrgbBlock:
    case vk::Format::eBc1RgbaUnormBlock:
    case vk::Format::eBc1RgbaSrgbBlock:
        return Kind::Bc1;
    case vk::Format::eBc2UnormBlock:
    case vk::Format::eBc2SrgbBlock:
        return Kind::Bc2;
    case vk::Format::eBc3UnormBlock:
    case vk::Format::eBc3SrgbBlock:
        return Kind::Bc3;
    case vk::Format::eBc4UnormBlock:
        return Kind::Bc4Unorm;
    case vk::Format::eBc4SnormBlock:
        return Kind::Bc4Snorm;
    case vk::Format::eBc5UnormBlock:
        return Kind::Bc5Unorm;
    case vk::Format::eBc5SnormBlock:
        return Kind::Bc5Snorm;
    case vk::Format::eBc6HUfloatBlock:
    case vk::Format::eBc6HSfloatBlock:
        return Kind::Bc6H;
    case vk::Format::eBc7UnormBlock:
    case vk::Format::eBc7SrgbBlock:
        return Kind::Bc7;
    default:
        return Kind::None;
    }
}

constexpr bool IsBc(vk::Format format) noexcept {
    return KindOf(format) != Kind::None;
}

/// Bytes per 4x4 block; 0 when `format` is not BCn.
constexpr u32 BlockBytes(vk::Format format) noexcept {
    switch (KindOf(format)) {
    case Kind::None:
        return 0;
    case Kind::Bc1:
    case Kind::Bc4Unorm:
    case Kind::Bc4Snorm:
        return 8;
    default:
        return 16;
    }
}

/// The format the VkImage is created with (sampled by shaders); eUndefined when `format` is not
/// BCn.
constexpr vk::Format DecodedFormat(vk::Format format) noexcept {
    switch (format) {
    case vk::Format::eBc1RgbUnormBlock:
    case vk::Format::eBc1RgbaUnormBlock:
    case vk::Format::eBc2UnormBlock:
    case vk::Format::eBc3UnormBlock:
    case vk::Format::eBc7UnormBlock:
        return vk::Format::eR8G8B8A8Unorm;
    case vk::Format::eBc1RgbSrgbBlock:
    case vk::Format::eBc1RgbaSrgbBlock:
    case vk::Format::eBc2SrgbBlock:
    case vk::Format::eBc3SrgbBlock:
    case vk::Format::eBc7SrgbBlock:
        return vk::Format::eR8G8B8A8Srgb;
    case vk::Format::eBc4UnormBlock:
        return vk::Format::eR8Unorm;
    case vk::Format::eBc4SnormBlock:
        return vk::Format::eR8Snorm;
    case vk::Format::eBc5UnormBlock:
        return vk::Format::eR8G8Unorm;
    case vk::Format::eBc5SnormBlock:
        return vk::Format::eR8G8Snorm;
    case vk::Format::eBc6HUfloatBlock:
    case vk::Format::eBc6HSfloatBlock:
        return vk::Format::eR16G16B16A16Sfloat;
    default:
        return vk::Format::eUndefined;
    }
}

/// Bytes per texel of DecodedFormat(format); 0 when `format` is not BCn.
constexpr u32 DecodedTexelBytes(vk::Format format) noexcept {
    switch (KindOf(format)) {
    case Kind::None:
        return 0;
    case Kind::Bc4Unorm:
    case Kind::Bc4Snorm:
        return 1;
    case Kind::Bc5Unorm:
    case Kind::Bc5Snorm:
        return 2;
    case Kind::Bc6H:
        return 8;
    default:
        return 4;
    }
}

/// The format of the storage view the decoder writes through (sRGB images take a UNORM view,
/// the image is created with the mutable-format flag).
constexpr vk::Format StorageFormat(vk::Format format) noexcept {
    const vk::Format decoded = DecodedFormat(format);
    return decoded == vk::Format::eR8G8B8A8Srgb ? vk::Format::eR8G8B8A8Unorm : decoded;
}

constexpr bool IsSigned(vk::Format format) noexcept {
    return format == vk::Format::eBc4SnormBlock || format == vk::Format::eBc5SnormBlock ||
           format == vk::Format::eBc6HSfloatBlock;
}

} // namespace VideoCore::BcFormats
