// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <optional>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#include <fmt/ranges.h>

#include "common/assert.h"
#include "common/debug.h"
#include "common/types.h"
#include "imgui/renderer/imgui_core.h"
#include "sdl_window.h"
#include "video_core/renderer_vulkan/legacy_vertex_attributes.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_device_profile.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_memory_budget.h"
#include "video_core/renderer_vulkan/vk_null_resources.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_render_pass_cache.h"
#include "video_core/renderer_vulkan/vk_startup_error.h"
#include "video_core/texture_cache/bc_formats.h"

#include <vk_mem_alloc.h>

#ifdef __ANDROID__
#include "AndroidVulkanDriver.h"
#include "lumen/android_session_failure.h"
#endif

namespace Vulkan {

namespace {

std::vector<vk::PhysicalDevice> EnumeratePhysicalDevices(vk::UniqueInstance& instance) {
    auto [devices_result, devices] = instance->enumeratePhysicalDevices();
    CheckVulkanStartupResult(devices_result, "enumerate graphics devices");
    return std::move(devices);
}

std::vector<std::string> GetSupportedExtensions(vk::PhysicalDevice physical) {
    const auto [extensions_result, extensions] = physical.enumerateDeviceExtensionProperties();
    CheckVulkanStartupResult(extensions_result, "read the GPU's supported extensions");
    std::vector<std::string> supported_extensions;
    supported_extensions.reserve(extensions.size());
    for (const auto& extension : extensions) {
        supported_extensions.emplace_back(extension.extensionName.data());
    }
    return supported_extensions;
}

[[maybe_unused]] bool HasExtension(const std::vector<std::string>& extensions,
                                   std::string_view name) {
    return std::ranges::find(extensions, name) != extensions.end();
}

/// Mid-range tier: a device below Vulkan 1.3 without VK_KHR_format_feature_flags2 cannot fill
/// VkFormatProperties3 (it would stay zero and mark every format unsupported). Its 32-bit flags
/// are widened instead; the storage-without-format bits, which only exist in the 64-bit flags,
/// follow from the matching device features.
struct LegacyFormatQuery {
    bool storage_read_without_format{};
    bool storage_write_without_format{};
};

vk::FormatFeatureFlags2 WidenFormatFeatures(vk::FormatFeatureFlags flags,
                                            const LegacyFormatQuery& legacy) {
    vk::FormatFeatureFlags2 widened{
        static_cast<VkFormatFeatureFlags2>(static_cast<VkFormatFeatureFlags>(flags))};
    if (widened & vk::FormatFeatureFlagBits2::eStorageImage) {
        if (legacy.storage_read_without_format) {
            widened |= vk::FormatFeatureFlagBits2::eStorageReadWithoutFormat;
        }
        if (legacy.storage_write_without_format) {
            widened |= vk::FormatFeatureFlagBits2::eStorageWriteWithoutFormat;
        }
    }
    return widened;
}

vk::FormatProperties3 GetFormatProperties(vk::PhysicalDevice physical, vk::Format format,
                                          const LegacyFormatQuery* legacy) {
    if (legacy) {
        const vk::FormatProperties properties = physical.getFormatProperties(format);
        vk::FormatProperties3 properties3{};
        properties3.linearTilingFeatures =
            WidenFormatFeatures(properties.linearTilingFeatures, *legacy);
        properties3.optimalTilingFeatures =
            WidenFormatFeatures(properties.optimalTilingFeatures, *legacy);
        properties3.bufferFeatures = WidenFormatFeatures(properties.bufferFeatures, *legacy);
        return properties3;
    }
    vk::FormatProperties3 properties3{};
    vk::FormatProperties2 properties2 = {
        .pNext = &properties3,
    };
    physical.getFormatProperties2(format, &properties2);
    return properties3;
}

std::unordered_map<vk::Format, vk::FormatProperties3> GetFormatProperties(
    vk::PhysicalDevice physical, const LegacyFormatQuery* legacy) {
    const auto query = [physical, legacy](vk::Format format) {
        return GetFormatProperties(physical, format, legacy);
    };
    std::unordered_map<vk::Format, vk::FormatProperties3> format_properties;
    for (const auto& format_info : LiverpoolToVK::SurfaceFormats()) {
        const auto format = format_info.vk_format;
        if (!format_properties.contains(format)) {
            format_properties.emplace(format, query(format));
        }
    }
    for (const auto& format_info : LiverpoolToVK::DepthFormats()) {
        const auto format = format_info.vk_format;
        if (!format_properties.contains(format)) {
            format_properties.emplace(format, query(format));
        }
    }
    // Other miscellaneous formats, e.g. for color buffers, swizzles, or compatibility
    static constexpr std::array misc_formats = {
        vk::Format::eA2R10G10B10UnormPack32,
        vk::Format::eB8G8R8A8Unorm,
        vk::Format::eB8G8R8A8Srgb,
        vk::Format::eD24UnormS8Uint,
    };
    for (const auto& format : misc_formats) {
        if (!format_properties.contains(format)) {
            format_properties.emplace(format, query(format));
        }
    }
    return format_properties;
}

std::string GetReadableVersion(u32 version) {
    return fmt::format("{}.{}.{}", VK_VERSION_MAJOR(version), VK_VERSION_MINOR(version),
                       VK_VERSION_PATCH(version));
}

} // Anonymous namespace

Instance::Instance(bool enable_validation, bool enable_crash_diagnostic)
    : instance{CreateInstance(Frontend::WindowSystemType::Headless, enable_validation,
                              enable_crash_diagnostic)},
      physical_devices{EnumeratePhysicalDevices(instance)} {}

Instance::Instance(Frontend::WindowSDL& window, s32 physical_device_index,
                   bool enable_validation /*= false*/, bool enable_crash_diagnostic /*= false*/)
    : instance{CreateInstance(window.GetWindowInfo().type, enable_validation,
                              enable_crash_diagnostic, &loader_version)},
      physical_devices{EnumeratePhysicalDevices(instance)} {
    const std::size_t num_physical_devices = physical_devices.size();
    if (num_physical_devices == 0) {
        throw StartupError("The selected Vulkan driver did not report any GPU.");
    }
    LOG_INFO(Render_Vulkan, "Found {} physical devices", num_physical_devices);

    if (physical_device_index < 0) {
        std::vector<std::tuple<size_t, vk::PhysicalDeviceProperties, vk::PhysicalDeviceMemoryProperties>>
            candidates;
        for (auto const& physical : physical_devices) {
            candidates.emplace_back(candidates.size(), physical.getProperties(), physical.getMemoryProperties());
        }
        std::sort(candidates.begin(), candidates.end(), [](const auto& left, const auto& right) {
            const auto& left_prop = std::get<1>(left);
            const auto& right_prop = std::get<1>(right);
            const bool left_supports_api = left_prop.apiVersion >= TargetVulkanApiVersion;
            const bool right_supports_api = right_prop.apiVersion >= TargetVulkanApiVersion;
            if (left_supports_api != right_supports_api) {
                return left_supports_api;
            }

            const bool left_is_discrete =
                left_prop.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
            const bool right_is_discrete =
                right_prop.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
            if (left_is_discrete != right_is_discrete) {
                return left_is_discrete;
            }

            constexpr auto get_mem = [](const vk::PhysicalDeviceMemoryProperties& mem) -> size_t {
                size_t max = 0;
                for (u32 i = 0; i < mem.memoryHeapCount; i++) {
                    const vk::MemoryHeap& heap = mem.memoryHeaps[i];
                    if (heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal && heap.size > max) {
                        max = heap.size;
                    }
                }
                return max;
            };
            size_t left_mem_size = get_mem(std::get<2>(left));
            size_t right_mem_size = get_mem(std::get<2>(right));
            return left_mem_size > right_mem_size;
        });
        physical_device = physical_devices[std::get<0>(candidates.front())];
    } else {
        if (static_cast<std::size_t>(physical_device_index) >= num_physical_devices) {
            throw StartupError(fmt::format(
                "The selected Vulkan GPU index {} is unavailable ({} devices found).",
                physical_device_index, num_physical_devices));
        }

        physical_device = physical_devices[physical_device_index];
    }

    properties = physical_device.getProperties();
#ifdef __ANDROID__
    if (LumenAndroidVulkanIsSystemDriver() &&
        (properties.deviceType == vk::PhysicalDeviceType::eIntegratedGpu ||
         properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu)) {
        Lumen::Gen4::ObserveAndroidVulkanDevice(properties.deviceName.data());
    }
#endif
    RequireVulkanVersion("The selected graphics driver", loader_version);
    RequireVulkanVersion(properties.deviceName.data(), properties.apiVersion);
    if (enable_validation) {
        debug_callback = CreateDebugCallback(*instance);
    }
    available_extensions = GetSupportedExtensions(physical_device);
    {
        // Mid-range tier: below Vulkan 1.3 the 64-bit format flags need their extension.
        std::optional<LegacyFormatQuery> legacy_formats;
#if !defined(LUMEN_GEN4_NATIVE_METAL)
        if (properties.apiVersion < VK_API_VERSION_1_3 &&
            !HasExtension(available_extensions, VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME)) {
            const vk::PhysicalDeviceFeatures device_features = physical_device.getFeatures();
            legacy_formats = LegacyFormatQuery{
                .storage_read_without_format =
                    static_cast<bool>(device_features.shaderStorageImageReadWithoutFormat),
                .storage_write_without_format =
                    static_cast<bool>(device_features.shaderStorageImageWriteWithoutFormat),
            };
            LOG_INFO(Render_Vulkan, "Mid-range tier: format features read from the 32-bit flags");
        }
#endif
        format_properties = GetFormatProperties(
            physical_device, legacy_formats ? &*legacy_formats : nullptr);
    }
    memory_properties = physical_device.getMemoryProperties();
    CollectDeviceParameters();
    CreateDevice();
    std::fprintf(stderr, "LUMEN_HOST_INSTANCE_DEVICE_READY\n");
    CollectPhysicalMemoryInfo();
    std::fprintf(stderr, "LUMEN_HOST_INSTANCE_MEMORY_READY\n");
    CollectImageFormatInfo();
    std::fprintf(stderr, "LUMEN_HOST_INSTANCE_FORMATS_READY\n");
    CollectToolingInfo();
    if (UsingMidRangeTier() && !IsNullDescriptorSupported()) {
        // Without VK_EXT_robustness2 nullDescriptor, unbound descriptors and vertex buffers
        // point at these zero-filled objects instead of VK_NULL_HANDLE.
        null_resources = std::make_unique<NullResources>(*this);
    }
    std::fprintf(stderr, "LUMEN_HOST_INSTANCE_READY\n");
}

Instance::~Instance() {
    if (ImGui::GetCurrentContext() != nullptr) ImGui::Core::Shutdown(GetDevice());
    null_resources.reset();
    vmaDestroyAllocator(allocator);
}

std::string Instance::GetDriverVersionName() {
    // Extracted from
    // https://github.com/SaschaWillems/vulkan.gpuinfo.org/blob/5dddea46ea1120b0df14eef8f15ff8e318e35462/functions.php#L308-L314
    const u32 version = properties.driverVersion;
    if (driver_id == vk::DriverId::eNvidiaProprietary) {
        const u32 major = (version >> 22) & 0x3ff;
        const u32 minor = (version >> 14) & 0x0ff;
        const u32 secondary = (version >> 6) & 0x0ff;
        const u32 tertiary = version & 0x003f;
        return fmt::format("{}.{}.{}.{}", major, minor, secondary, tertiary);
    }
    if (driver_id == vk::DriverId::eIntelProprietaryWindows) {
        const u32 major = version >> 14;
        const u32 minor = version & 0x3fff;
        return fmt::format("{}.{}", major, minor);
    }
    return GetReadableVersion(version);
}

void Instance::CreateDevice() {
    // Mid-range tier (vk_device_profile.h): below Vulkan 1.3 the renderer takes the promoted
    // features from their extensions; below 1.2 the core 1.1/1.2 feature structs go too.
    DeviceTier tier{};
    const u32 device_api = VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(properties.apiVersion),
                                               VK_API_VERSION_MINOR(properties.apiVersion), 0);
    // The instance is created at the loader's version, so a newer device behind an older loader
    // only offers the loader's core version.
    const u32 loader_api = VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(loader_version),
                                               VK_API_VERSION_MINOR(loader_version), 0);
    const u32 effective_api = loader_version ? std::min(device_api, loader_api) : device_api;
    tier.api_version = std::min(effective_api, TargetVulkanApiVersion);
    {
        // Imagination's PCI vendor id, or the device name for drivers that report another id.
        std::string name = properties.deviceName.data();
        std::ranges::transform(name, name.begin(), [](unsigned char c) { return std::tolower(c); });
        tier.powervr = properties.vendorID == 0x1010 || name.find("powervr") != std::string::npos;
        tier.tile_based = tier.powervr || properties.vendorID == 0x13B5 ||
                          name.find("mali") != std::string::npos;
    }
#if !defined(LUMEN_GEN4_NATIVE_METAL)
    tier.below_13 = effective_api < VK_API_VERSION_1_3;
    tier.below_12 = effective_api < VK_API_VERSION_1_2;
#endif
    auto feature_chain =
        vk::StructureChain<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
                          vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features,
                          vk::PhysicalDeviceMaintenance7FeaturesKHR,
                          vk::PhysicalDeviceMaintenance8FeaturesKHR,
                          vk::PhysicalDeviceCustomBorderColorFeaturesEXT,
                          vk::PhysicalDeviceDepthClipControlFeaturesEXT,
                          vk::PhysicalDeviceDepthClipEnableFeaturesEXT,
                          vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT,
                          vk::PhysicalDeviceVertexAttributeDivisorFeatures,
                          vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR,
                          vk::PhysicalDeviceLegacyVertexAttributesFeaturesEXT,
                          vk::PhysicalDeviceProvokingVertexFeaturesEXT,
                          vk::PhysicalDeviceImageViewMinLodFeaturesEXT,
                          vk::PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT,
                          vk::PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT,
                          vk::PhysicalDeviceRobustness2FeaturesEXT,
                          vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT,
                          vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT,
                          vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT,
                          vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR,
                          vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT,
                          vk::PhysicalDeviceShaderClockFeaturesKHR
#if defined(LUMEN_GEN4_NATIVE_METAL)
                          ,
                          vk::PhysicalDeviceDynamicRenderingFeatures,
                          vk::PhysicalDeviceSynchronization2Features,
                          vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT,
                          vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT
#else
                          ,
                          vk::PhysicalDeviceDynamicRenderingFeatures,
                          vk::PhysicalDeviceSynchronization2Features,
                          vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT,
                          vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT,
                          vk::PhysicalDevice16BitStorageFeatures,
                          vk::PhysicalDeviceShaderDrawParametersFeatures,
                          vk::PhysicalDeviceTimelineSemaphoreFeatures,
                          vk::PhysicalDeviceBufferDeviceAddressFeatures,
                          vk::PhysicalDevice8BitStorageFeatures,
                          vk::PhysicalDeviceShaderFloat16Int8Features,
                          vk::PhysicalDeviceScalarBlockLayoutFeatures,
                          vk::PhysicalDeviceUniformBufferStandardLayoutFeatures,
                          vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures,
                          vk::PhysicalDeviceHostQueryResetFeatures,
                          vk::PhysicalDeviceShaderAtomicInt64Features,
                          vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures,
                          vk::PhysicalDeviceSubgroupSizeControlFeatures,
                          vk::PhysicalDeviceImageRobustnessFeatures,
                          vk::PhysicalDeviceMaintenance4Features
#endif
                          >{};
#if !defined(LUMEN_GEN4_NATIVE_METAL)
    // Mid-range tier: a struct the driver's version does not know is not chained; the 1.2/1.3
    // features then come from the per-extension structs linked in their place.
    if (tier.below_12) {
        feature_chain.unlink<vk::PhysicalDeviceVulkan11Features>();
        feature_chain.unlink<vk::PhysicalDeviceVulkan12Features>();
    } else {
        feature_chain.unlink<vk::PhysicalDevice16BitStorageFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceShaderDrawParametersFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceTimelineSemaphoreFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceBufferDeviceAddressFeatures>();
        feature_chain.unlink<vk::PhysicalDevice8BitStorageFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceShaderFloat16Int8Features>();
        feature_chain.unlink<vk::PhysicalDeviceScalarBlockLayoutFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceUniformBufferStandardLayoutFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceHostQueryResetFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceShaderAtomicInt64Features>();
    }
    if (tier.below_13) {
        feature_chain.unlink<vk::PhysicalDeviceVulkan13Features>();
    } else {
        feature_chain.unlink<vk::PhysicalDeviceDynamicRenderingFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceSynchronization2Features>();
        feature_chain.unlink<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
        feature_chain.unlink<vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT>();
        feature_chain.unlink<vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceSubgroupSizeControlFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceImageRobustnessFeatures>();
        feature_chain.unlink<vk::PhysicalDeviceMaintenance4Features>();
    }
#endif
    VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceFeatures2(
        static_cast<VkPhysicalDevice>(physical_device),
        reinterpret_cast<VkPhysicalDeviceFeatures2*>(
            &feature_chain.get<vk::PhysicalDeviceFeatures2>()));
    features = feature_chain.get().features;
    LOG_INFO(Render_Vulkan, "GPU_ClipCull: clip={} cull={} combined={} featClip={} featCull={}",
             properties.limits.maxClipDistances, properties.limits.maxCullDistances,
             properties.limits.maxCombinedClipAndCullDistances,
             static_cast<bool>(features.shaderClipDistance),
             static_cast<bool>(features.shaderCullDistance));

    auto properties_chain = vk::StructureChain<
        vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan11Properties,
        vk::PhysicalDeviceVulkan12Properties, vk::PhysicalDeviceVulkan13Properties,
        vk::PhysicalDevicePushDescriptorPropertiesKHR, vk::PhysicalDeviceMaintenance7PropertiesKHR,
        vk::PhysicalDeviceSubgroupProperties, vk::PhysicalDeviceSubgroupSizeControlProperties,
        vk::PhysicalDeviceFloatControlsProperties>{};
    // Mid-range tier: below 1.2 the float-control limits come from VK_KHR_shader_float_controls,
    // which a Vulkan 1.1 driver may not have at all.
    const bool float_controls_extension =
        tier.below_12 &&
        HasExtension(available_extensions, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME);
    if (!float_controls_extension) {
        properties_chain.unlink<vk::PhysicalDeviceFloatControlsProperties>();
    }
    if (tier.below_12) {
        properties_chain.unlink<vk::PhysicalDeviceVulkan11Properties>();
        properties_chain.unlink<vk::PhysicalDeviceVulkan12Properties>();
    } else {
        properties_chain.unlink<vk::PhysicalDeviceSubgroupProperties>();
    }
    if (tier.below_13) {
        properties_chain.unlink<vk::PhysicalDeviceVulkan13Properties>();
    } else {
        properties_chain.unlink<vk::PhysicalDeviceSubgroupSizeControlProperties>();
    }
    VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceProperties2(
        static_cast<VkPhysicalDevice>(physical_device),
        reinterpret_cast<VkPhysicalDeviceProperties2*>(
            &properties_chain.get<vk::PhysicalDeviceProperties2>()));
    vk11_props = properties_chain.get<vk::PhysicalDeviceVulkan11Properties>();
    vk12_props = properties_chain.get<vk::PhysicalDeviceVulkan12Properties>();
    vk13_props = properties_chain.get<vk::PhysicalDeviceVulkan13Properties>();
    if (tier.below_12) {
        const auto& subgroup = properties_chain.get<vk::PhysicalDeviceSubgroupProperties>();
        vk11_props.subgroupSize = subgroup.subgroupSize;
        vk11_props.subgroupSupportedStages = subgroup.supportedStages;
        vk11_props.subgroupSupportedOperations = subgroup.supportedOperations;
        vk11_props.subgroupQuadOperationsInAllStages = subgroup.quadOperationsInAllStages;
        // The 1.2 properties struct was not queried: only the float-control fields are read
        // from it, and they stay "unsupported" unless the extension provides them.
        vk12_props = vk::PhysicalDeviceVulkan12Properties{};
        vk12_props.denormBehaviorIndependence = vk::ShaderFloatControlsIndependence::eNone;
        vk12_props.roundingModeIndependence = vk::ShaderFloatControlsIndependence::eNone;
        if (float_controls_extension) {
            const auto& fc = properties_chain.get<vk::PhysicalDeviceFloatControlsProperties>();
            vk12_props.denormBehaviorIndependence = fc.denormBehaviorIndependence;
            vk12_props.roundingModeIndependence = fc.roundingModeIndependence;
            vk12_props.shaderSignedZeroInfNanPreserveFloat16 =
                fc.shaderSignedZeroInfNanPreserveFloat16;
            vk12_props.shaderSignedZeroInfNanPreserveFloat32 =
                fc.shaderSignedZeroInfNanPreserveFloat32;
            vk12_props.shaderSignedZeroInfNanPreserveFloat64 =
                fc.shaderSignedZeroInfNanPreserveFloat64;
            vk12_props.shaderDenormPreserveFloat16 = fc.shaderDenormPreserveFloat16;
            vk12_props.shaderDenormPreserveFloat32 = fc.shaderDenormPreserveFloat32;
            vk12_props.shaderDenormPreserveFloat64 = fc.shaderDenormPreserveFloat64;
            vk12_props.shaderDenormFlushToZeroFloat16 = fc.shaderDenormFlushToZeroFloat16;
            vk12_props.shaderDenormFlushToZeroFloat32 = fc.shaderDenormFlushToZeroFloat32;
            vk12_props.shaderDenormFlushToZeroFloat64 = fc.shaderDenormFlushToZeroFloat64;
            vk12_props.shaderRoundingModeRTZFloat16 = fc.shaderRoundingModeRTZFloat16;
            vk12_props.shaderRoundingModeRTZFloat32 = fc.shaderRoundingModeRTZFloat32;
            vk12_props.shaderRoundingModeRTZFloat64 = fc.shaderRoundingModeRTZFloat64;
        }
    }
    if (tier.below_13) {
        const auto& size_control =
            properties_chain.get<vk::PhysicalDeviceSubgroupSizeControlProperties>();
        vk13_props.minSubgroupSize = size_control.minSubgroupSize;
        vk13_props.maxSubgroupSize = size_control.maxSubgroupSize;
        vk13_props.maxComputeWorkgroupSubgroups = size_control.maxComputeWorkgroupSubgroups;
        vk13_props.requiredSubgroupSizeStages = size_control.requiredSubgroupSizeStages;
    }
    push_descriptor_props = properties_chain.get<vk::PhysicalDevicePushDescriptorPropertiesKHR>();
    LOG_INFO(Render_Vulkan, "Physical device subgroup size {}", vk11_props.subgroupSize);

    // 96, not 64: the mid-range tier enables up to ~20 promoted-feature extensions of its own,
    // and pushing past a static_vector's capacity is not a recoverable error.
    boost::container::static_vector<const char*, 96> enabled_extensions;
    const auto add_extension = [&](std::string_view extension) -> bool {
        const auto result =
            std::find_if(available_extensions.begin(), available_extensions.end(),
                         [&](const std::string& name) { return name == extension; });

        if (result != available_extensions.end()) {
            LOG_INFO(Render_Vulkan, "Enabling extension: {}", extension);
            enabled_extensions.push_back(extension.data());
            return true;
        }

        LOG_WARNING(Render_Vulkan, "Extension {} unavailable.", extension);
        return false;
    };

    // Required
    constexpr const char* required_extensions[] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
#if defined(LUMEN_GEN4_NATIVE_METAL)
        VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
        VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME,
#endif
    };
    for (const auto* extension : required_extensions) {
        if (!add_extension(extension)) {
            throw StartupError(fmt::format(
                "The graphics driver lacks the required Vulkan device extension {}.", extension));
        }
    }
    // VK_KHR_push_descriptor is optional. A queried maxPushDescriptors value alone
    // does not establish that the extension is available and enabled. All descriptor
    // layouts must check this capability before selecting the push-descriptor path.
    // PowerVR: pushing 10-20 descriptors per draw overruns a driver heap block (corruption and
    // crashes in later calls), so the descriptor-set fallback is used there.
    // LUMEN_PUSH_DESCRIPTORS=1 re-enables them for comparison.
    {
        const char* push_env = std::getenv("LUMEN_PUSH_DESCRIPTORS");
        const bool allow_push = push_env ? push_env[0] == '1' : !tier.powervr;
        push_descriptor = allow_push && add_extension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
    }
    // VK_EXT_vertex_attribute_divisor is also optional. When unavailable, instanced
    // (step-rate) vertex fetch silently degrades to per-vertex (divisor=1). Per-vertex
    // attributes are unaffected. Mali/Immortalis drivers do not expose this extension.
    vertex_attribute_divisor =
        feature_chain.get<vk::PhysicalDeviceVertexAttributeDivisorFeatures>().vertexAttributeInstanceRateDivisor &&
        add_extension(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);

    // Optional
    const auto& maintenance7_props = properties_chain.get<vk::PhysicalDeviceMaintenance7PropertiesKHR>();
    separate_depth_stencil_attachment_access =
        feature_chain.get<vk::PhysicalDeviceMaintenance7FeaturesKHR>().maintenance7 &&
        maintenance7_props.separateDepthStencilAttachmentAccess &&
        add_extension(VK_KHR_MAINTENANCE_7_EXTENSION_NAME);
    maintenance_8 = feature_chain.get<vk::PhysicalDeviceMaintenance8FeaturesKHR>().maintenance8 &&
                    add_extension(VK_KHR_MAINTENANCE_8_EXTENSION_NAME);
    attachment_feedback_loop =
        feature_chain.get<vk::PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT>().attachmentFeedbackLoopLayout &&
        feature_chain.get<vk::PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT>().attachmentFeedbackLoopDynamicState &&
        add_extension(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME);
    if (attachment_feedback_loop) {
        attachment_feedback_loop =
            add_extension(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_EXTENSION_NAME);
        if (!attachment_feedback_loop) {
            // We want both extensions so remove the first if the second isn't available
            enabled_extensions.pop_back();
        }
    }
    depth_range_unrestricted = add_extension(VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME);
    dynamic_state_3 = add_extension(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
    if (dynamic_state_3) {
        dynamic_state_3_features =
            feature_chain.get<vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT>();
        LOG_INFO(Render_Vulkan, "- extendedDynamicState3ColorWriteMask: {}",
                 dynamic_state_3_features.extendedDynamicState3ColorWriteMask);
    }
    robustness2 = add_extension(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
    if (robustness2) {
        robustness2_features = feature_chain.get<vk::PhysicalDeviceRobustness2FeaturesEXT>();
        LOG_INFO(Render_Vulkan, "- robustBufferAccess2: {}",
                 robustness2_features.robustBufferAccess2);
        LOG_INFO(Render_Vulkan, "- robustImageAccess2: {}",
                 robustness2_features.robustImageAccess2);
        LOG_INFO(Render_Vulkan, "- nullDescriptor: {}", robustness2_features.nullDescriptor);
    }
    custom_border_color = feature_chain.get<vk::PhysicalDeviceCustomBorderColorFeaturesEXT>().customBorderColors &&
                          add_extension(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
    depth_clip_control = feature_chain.get<vk::PhysicalDeviceDepthClipControlFeaturesEXT>().depthClipControl &&
                        add_extension(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    depth_clip_enable = feature_chain.get<vk::PhysicalDeviceDepthClipEnableFeaturesEXT>().depthClipEnable &&
                       add_extension(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME);
    vertex_input_dynamic_state =
        feature_chain.get<vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT>().vertexInputDynamicState &&
        add_extension(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME);
    list_restart = add_extension(VK_EXT_PRIMITIVE_TOPOLOGY_LIST_RESTART_EXTENSION_NAME);
    if (list_restart) {
        list_restart_features =
            feature_chain.get<vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT>();
        LOG_INFO(Render_Vulkan, "- primitiveTopologyListRestart: {}",
                 list_restart_features.primitiveTopologyListRestart);
        LOG_INFO(Render_Vulkan, "- primitiveTopologyPatchListRestart: {}",
                 list_restart_features.primitiveTopologyPatchListRestart);
    }
    amd_shader_explicit_vertex_parameter =
        add_extension(VK_AMD_SHADER_EXPLICIT_VERTEX_PARAMETER_EXTENSION_NAME);
    if (!amd_shader_explicit_vertex_parameter) {
        fragment_shader_barycentric =
            feature_chain.get<vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR>().fragmentShaderBarycentric &&
            add_extension(VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME);
    }
    if (ShouldDisableLegacyVertexAttributes(properties.deviceName)) {
        LOG_WARNING(Render_Vulkan,
                    "Disabling VK_EXT_legacy_vertex_attributes on {} so integer "
                    "vertex attributes use shader NumberClass conversion",
                    GetModelName());
        legacy_vertex_attributes = false;
    } else {
        legacy_vertex_attributes =
            feature_chain.get<vk::PhysicalDeviceLegacyVertexAttributesFeaturesEXT>().legacyVertexAttributes &&
            add_extension(VK_EXT_LEGACY_VERTEX_ATTRIBUTES_EXTENSION_NAME);
    }
    provoking_vertex = feature_chain.get<vk::PhysicalDeviceProvokingVertexFeaturesEXT>().provokingVertexLast &&
                      add_extension(VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
    shader_stencil_export = add_extension(VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME);
    image_load_store_lod = add_extension(VK_AMD_SHADER_IMAGE_LOAD_STORE_LOD_EXTENSION_NAME);
    amd_gcn_shader = add_extension(VK_AMD_GCN_SHADER_EXTENSION_NAME);
    amd_shader_trinary_minmax = add_extension(VK_AMD_SHADER_TRINARY_MINMAX_EXTENSION_NAME);
    nv_framebuffer_mixed_samples = add_extension(VK_NV_FRAMEBUFFER_MIXED_SAMPLES_EXTENSION_NAME);
    amd_mixed_attachment_samples = add_extension(VK_AMD_MIXED_ATTACHMENT_SAMPLES_EXTENSION_NAME);
    shader_atomic_float = add_extension(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
    shader_atomic_float2 = add_extension(VK_EXT_SHADER_ATOMIC_FLOAT_2_EXTENSION_NAME);
    if (shader_atomic_float2) {
        shader_atomic_float2_features =
            feature_chain.get<vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT>();
        LOG_INFO(Render_Vulkan, "- shaderBufferFloat32AtomicMinMax: {}",
                 shader_atomic_float2_features.shaderBufferFloat32AtomicMinMax);
        LOG_INFO(Render_Vulkan, "- shaderImageFloat32AtomicMinMax: {}",
                 shader_atomic_float2_features.shaderImageFloat32AtomicMinMax);
    }
    workgroup_memory_explicit_layout =
        add_extension(VK_KHR_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_EXTENSION_NAME);
    if (workgroup_memory_explicit_layout) {
        workgroup_memory_explicit_layout_features =
            feature_chain.get<vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR>();
        LOG_INFO(Render_Vulkan, "- workgroupMemoryExplicitLayout: {}",
                 workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout);
        LOG_INFO(Render_Vulkan, "- workgroupMemoryExplicitLayoutScalarBlockLayout: {}",
                 workgroup_memory_explicit_layout_features
                     .workgroupMemoryExplicitLayoutScalarBlockLayout);
        LOG_INFO(
            Render_Vulkan, "- workgroupMemoryExplicitLayout16BitAccess: {}",
            workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout16BitAccess);
    }
    image_2d_view_of_3d = add_extension(VK_EXT_IMAGE_2D_VIEW_OF_3D_EXTENSION_NAME);
    if (image_2d_view_of_3d) {
        image_2d_view_of_3d_features =
            feature_chain.get<vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT>();
        LOG_INFO(Render_Vulkan, "- image2DViewOf3D: {}",
                 image_2d_view_of_3d_features.image2DViewOf3D);
        LOG_INFO(Render_Vulkan, "- sampler2DViewOf3D: {}",
                 image_2d_view_of_3d_features.sampler2DViewOf3D);
    }
    image_view_min_lod = feature_chain.get<vk::PhysicalDeviceImageViewMinLodFeaturesEXT>().minLod &&
                        add_extension(VK_EXT_IMAGE_VIEW_MIN_LOD_EXTENSION_NAME);
    supports_memory_budget = add_extension(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    shader_clock = add_extension(VK_KHR_SHADER_CLOCK_EXTENSION_NAME);
    if (shader_clock) {
        shader_clock_features = feature_chain.get<vk::PhysicalDeviceShaderClockFeaturesKHR>();
        LOG_INFO(Render_Vulkan, "- shaderSubgroupClock: {}",
                 shader_clock_features.shaderSubgroupClock);
    }
    const bool calibrated_timestamps =
        TRACY_GPU_ENABLED ? add_extension(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) : false;

    const auto family_properties = physical_device.getQueueFamilyProperties();
    bool graphics_queue_found = false;
    for (std::size_t i = 0; i < family_properties.size(); i++) {
        const u32 index = static_cast<u32>(i);
        if (family_properties[i].queueFlags & vk::QueueFlagBits::eGraphics) {
            queue_family_index = index;
            graphics_queue_found = true;
        }
    }

    if (!graphics_queue_found) {
        throw StartupError("The selected Vulkan GPU has no graphics queue.");
    }

    static constexpr std::array queue_priorities = {1.0f};
    const vk::DeviceQueueCreateInfo queue_info = {
        .queueFamilyIndex = queue_family_index,
        .queueCount = static_cast<u32>(queue_priorities.size()),
        .pQueuePriorities = queue_priorities.data(),
    };

    auto vk11_features = feature_chain.get<vk::PhysicalDeviceVulkan11Features>();
    // Mid-range tier: which promoted-feature extensions were enabled (all false at 1.3+).
    [[maybe_unused]] bool ext_timeline{}, ext_bda{}, ext_8bit{}, ext_f16i8{}, ext_scalar{},
        ext_ubo_std{}, ext_sep_ds{}, ext_query_reset{}, ext_atomic64{}, ext_dynamic_rendering{},
        ext_sync2{}, ext_demote{}, ext_subgroup_size{}, ext_image_robustness{},
        ext_maintenance4{};
    vk12_features = feature_chain.get<vk::PhysicalDeviceVulkan12Features>();
    vk13_features = feature_chain.get<vk::PhysicalDeviceVulkan13Features>();
#if defined(LUMEN_GEN4_NATIVE_METAL)
    vk13_features.dynamicRendering = feature_chain.get<vk::PhysicalDeviceDynamicRenderingFeatures>().dynamicRendering;
    vk13_features.synchronization2 = feature_chain.get<vk::PhysicalDeviceSynchronization2Features>().synchronization2;
#endif
#if !defined(LUMEN_GEN4_NATIVE_METAL)
    // Mid-range tier: each promoted feature counts only when its extension could be enabled.
    if (tier.below_12) {
        // 16-bit storage and draw parameters are core 1.1: read, no extension needed.
        const auto& storage16 = feature_chain.get<vk::PhysicalDevice16BitStorageFeatures>();
        vk11_features.storageBuffer16BitAccess = storage16.storageBuffer16BitAccess;
        vk11_features.uniformAndStorageBuffer16BitAccess =
            storage16.uniformAndStorageBuffer16BitAccess;
        vk11_features.shaderDrawParameters =
            feature_chain.get<vk::PhysicalDeviceShaderDrawParametersFeatures>().shaderDrawParameters;
        // Render pass 2 carries separate depth/stencil layouts and the tier's render passes.
        add_extension(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
        ext_timeline =
            feature_chain.get<vk::PhysicalDeviceTimelineSemaphoreFeatures>().timelineSemaphore &&
            add_extension(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
        vk12_features.timelineSemaphore = ext_timeline;
        ext_bda =
            feature_chain.get<vk::PhysicalDeviceBufferDeviceAddressFeatures>().bufferDeviceAddress &&
            add_extension(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
        vk12_features.bufferDeviceAddress = ext_bda;
        const auto& storage8 = feature_chain.get<vk::PhysicalDevice8BitStorageFeatures>();
        ext_8bit = add_extension(VK_KHR_8BIT_STORAGE_EXTENSION_NAME);
        vk12_features.storageBuffer8BitAccess = ext_8bit && storage8.storageBuffer8BitAccess;
        vk12_features.uniformAndStorageBuffer8BitAccess =
            ext_8bit && storage8.uniformAndStorageBuffer8BitAccess;
        const auto& f16i8 = feature_chain.get<vk::PhysicalDeviceShaderFloat16Int8Features>();
        ext_f16i8 = add_extension(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
        vk12_features.shaderFloat16 = ext_f16i8 && f16i8.shaderFloat16;
        vk12_features.shaderInt8 = ext_f16i8 && f16i8.shaderInt8;
        ext_scalar =
            feature_chain.get<vk::PhysicalDeviceScalarBlockLayoutFeatures>().scalarBlockLayout &&
            add_extension(VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME);
        vk12_features.scalarBlockLayout = ext_scalar;
        ext_ubo_std = feature_chain.get<vk::PhysicalDeviceUniformBufferStandardLayoutFeatures>()
                          .uniformBufferStandardLayout &&
                      add_extension(VK_KHR_UNIFORM_BUFFER_STANDARD_LAYOUT_EXTENSION_NAME);
        vk12_features.uniformBufferStandardLayout = ext_ubo_std;
        ext_sep_ds = feature_chain.get<vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures>()
                         .separateDepthStencilLayouts &&
                     add_extension(VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME);
        vk12_features.separateDepthStencilLayouts = ext_sep_ds;
        ext_query_reset =
            feature_chain.get<vk::PhysicalDeviceHostQueryResetFeatures>().hostQueryReset &&
            add_extension(VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME);
        vk12_features.hostQueryReset = ext_query_reset;
        const auto& atomic64 = feature_chain.get<vk::PhysicalDeviceShaderAtomicInt64Features>();
        ext_atomic64 = add_extension(VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME);
        vk12_features.shaderBufferInt64Atomics = ext_atomic64 && atomic64.shaderBufferInt64Atomics;
        vk12_features.shaderSharedInt64Atomics = ext_atomic64 && atomic64.shaderSharedInt64Atomics;
        vk12_features.drawIndirectCount = add_extension(VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
        vk12_features.samplerMirrorClampToEdge =
            add_extension(VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME);
        vk12_features.shaderOutputLayer =
            add_extension(VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME);
        // The extension has no feature struct: it grants both exports at once.
        vk12_features.shaderOutputViewportIndex = vk12_features.shaderOutputLayer;
        // Shaders may declare SPV_KHR_float_controls only with the extension enabled.
        shader_float_controls =
            float_controls_extension && add_extension(VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME);
    }
    if (tier.below_13) {
        // Shaders declare StorageImageRead/WriteWithoutFormat. Below 1.3 that is legal through
        // the two core features or through this extension, which must then be enabled: the
        // constructor read the 64-bit format flags (FormatProperties3) exactly when it exists.
        const bool format_feature_flags2 =
            add_extension(VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME);
        if (!format_feature_flags2 && (!features.shaderStorageImageReadWithoutFormat ||
                                       !features.shaderStorageImageWriteWithoutFormat)) {
            LOG_WARNING(Render_Vulkan,
                        "Mid-range tier: neither {} nor storage-image read/write without format; "
                        "shaders using storage images may be rejected",
                        VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME);
        }
        ext_sync2 =
            feature_chain.get<vk::PhysicalDeviceSynchronization2Features>().synchronization2 &&
            add_extension(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
        vk13_features.synchronization2 = ext_sync2;
        // On 1.1, VK_KHR_dynamic_rendering depends on VK_KHR_depth_stencil_resolve (core 1.2).
        ext_dynamic_rendering =
            feature_chain.get<vk::PhysicalDeviceDynamicRenderingFeatures>().dynamicRendering &&
            (!tier.below_12 || add_extension(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME)) &&
            add_extension(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
        vk13_features.dynamicRendering = ext_dynamic_rendering;
        ext_demote = feature_chain.get<vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures>()
                         .shaderDemoteToHelperInvocation &&
                     add_extension(VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME);
        vk13_features.shaderDemoteToHelperInvocation = ext_demote;
        ext_subgroup_size =
            feature_chain.get<vk::PhysicalDeviceSubgroupSizeControlFeatures>().subgroupSizeControl &&
            add_extension(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
        vk13_features.subgroupSizeControl = ext_subgroup_size;
        ext_image_robustness =
            feature_chain.get<vk::PhysicalDeviceImageRobustnessFeatures>().robustImageAccess &&
            add_extension(VK_EXT_IMAGE_ROBUSTNESS_EXTENSION_NAME);
        vk13_features.robustImageAccess = ext_image_robustness;
        ext_maintenance4 =
            feature_chain.get<vk::PhysicalDeviceMaintenance4Features>().maintenance4 &&
            add_extension(VK_KHR_MAINTENANCE_4_EXTENSION_NAME);
        vk13_features.maintenance4 = ext_maintenance4;
        tier.dynamic_rendering = ext_dynamic_rendering;
        tier.extended_dynamic_state =
            feature_chain.get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>()
                .extendedDynamicState &&
            add_extension(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
        tier.extended_dynamic_state2 =
            feature_chain.get<vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT>()
                .extendedDynamicState2 &&
            add_extension(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME);
    }
#endif
    SetDeviceTier(tier);
    std::vector<std::string_view> missing;
    if (!vk12_features.timelineSemaphore) missing.emplace_back("timelineSemaphore");
    if (!vk12_features.bufferDeviceAddress) missing.emplace_back("bufferDeviceAddress");
    // The mid-range tier draws through render passes when dynamic rendering is absent.
    if (!vk13_features.dynamicRendering && !tier.below_13) missing.emplace_back("dynamicRendering");
    if (!vk13_features.synchronization2) missing.emplace_back("synchronization2");
    if (!missing.empty()) {
        throw StartupError(fmt::format(
            "The graphics driver lacks required Vulkan features ({}).", fmt::join(missing, ", ")));
    }
    vk::StructureChain device_chain = {
        vk::DeviceCreateInfo{
            .queueCreateInfoCount = 1u,
            .pQueueCreateInfos = &queue_info,
            .enabledExtensionCount = static_cast<u32>(enabled_extensions.size()),
            .ppEnabledExtensionNames = enabled_extensions.data(),
        },
        vk::PhysicalDeviceFeatures2{
            .features{
                .robustBufferAccess = features.robustBufferAccess,
                .imageCubeArray = features.imageCubeArray,
                .independentBlend = features.independentBlend,
                .geometryShader = features.geometryShader,
                .tessellationShader = features.tessellationShader,
                .sampleRateShading = features.sampleRateShading,
                .dualSrcBlend = features.dualSrcBlend,
                .logicOp = features.logicOp,
                .multiDrawIndirect = features.multiDrawIndirect,
                .depthClamp = features.depthClamp,
                .depthBiasClamp = features.depthBiasClamp,
                .fillModeNonSolid = features.fillModeNonSolid,
                .depthBounds = features.depthBounds,
                .wideLines = features.wideLines,
                .multiViewport = features.multiViewport,
                .samplerAnisotropy = features.samplerAnisotropy,
                .vertexPipelineStoresAndAtomics = features.vertexPipelineStoresAndAtomics,
                .fragmentStoresAndAtomics = features.fragmentStoresAndAtomics,
                .shaderImageGatherExtended = features.shaderImageGatherExtended,
                .shaderStorageImageExtendedFormats = features.shaderStorageImageExtendedFormats,
                .shaderStorageImageMultisample = features.shaderStorageImageMultisample,
                .shaderClipDistance = features.shaderClipDistance,
                .shaderCullDistance = features.shaderCullDistance,
                .shaderFloat64 = features.shaderFloat64,
                .shaderInt64 = features.shaderInt64,
                .shaderInt16 = features.shaderInt16,
            },
        },
        vk::PhysicalDeviceVulkan11Features{
            .storageBuffer16BitAccess = vk11_features.storageBuffer16BitAccess,
            .uniformAndStorageBuffer16BitAccess = vk11_features.uniformAndStorageBuffer16BitAccess,
            .shaderDrawParameters = vk11_features.shaderDrawParameters,
        },
        vk::PhysicalDeviceVulkan12Features{
            .samplerMirrorClampToEdge = vk12_features.samplerMirrorClampToEdge,
            .drawIndirectCount = vk12_features.drawIndirectCount,
            .storageBuffer8BitAccess = vk12_features.storageBuffer8BitAccess,
            .uniformAndStorageBuffer8BitAccess = vk12_features.uniformAndStorageBuffer8BitAccess,
            .shaderBufferInt64Atomics = vk12_features.shaderBufferInt64Atomics,
            .shaderSharedInt64Atomics = vk12_features.shaderSharedInt64Atomics,
            .shaderFloat16 = vk12_features.shaderFloat16,
            .shaderInt8 = vk12_features.shaderInt8,
            .scalarBlockLayout = vk12_features.scalarBlockLayout,
            .uniformBufferStandardLayout = vk12_features.uniformBufferStandardLayout,
            .separateDepthStencilLayouts = vk12_features.separateDepthStencilLayouts,
            .hostQueryReset = vk12_features.hostQueryReset,
            .timelineSemaphore = vk12_features.timelineSemaphore,
            .bufferDeviceAddress = vk12_features.bufferDeviceAddress,
            .shaderOutputLayer = vk12_features.shaderOutputLayer,
        },
        vk::PhysicalDeviceVulkan13Features{
            .robustImageAccess = vk13_features.robustImageAccess,
            .shaderDemoteToHelperInvocation = vk13_features.shaderDemoteToHelperInvocation,
            .subgroupSizeControl = vk13_features.subgroupSizeControl,
            .synchronization2 = vk13_features.synchronization2,
            .dynamicRendering = vk13_features.dynamicRendering,
            .maintenance4 = vk13_features.maintenance4,
        },
        vk::PhysicalDeviceDynamicRenderingFeatures{.dynamicRendering = vk13_features.dynamicRendering},
        vk::PhysicalDeviceSynchronization2Features{.synchronization2 = vk13_features.synchronization2},
        vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT{.extendedDynamicState = true},
        vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT{.extendedDynamicState2 = true},
        // Extensions
        vk::PhysicalDeviceCustomBorderColorFeaturesEXT{
            .customBorderColors = true,
        },
        vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT{
            .extendedDynamicState3ColorWriteMask =
                dynamic_state_3_features.extendedDynamicState3ColorWriteMask,
        },
        vk::PhysicalDeviceDepthClipControlFeaturesEXT{
            .depthClipControl = true,
        },
        vk::PhysicalDeviceDepthClipEnableFeaturesEXT{
            .depthClipEnable = true,
        },
        vk::PhysicalDeviceRobustness2FeaturesEXT{
            .robustBufferAccess2 = robustness2_features.robustBufferAccess2,
            .robustImageAccess2 = robustness2_features.robustImageAccess2,
            .nullDescriptor = robustness2_features.nullDescriptor,
        },
        vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT{
            .vertexInputDynamicState = true,
        },
        vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT{
            .primitiveTopologyListRestart = list_restart_features.primitiveTopologyListRestart,
            .primitiveTopologyPatchListRestart =
                list_restart_features.primitiveTopologyPatchListRestart,
        },
        vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR{
            .fragmentShaderBarycentric = true,
        },
        vk::PhysicalDeviceLegacyVertexAttributesFeaturesEXT{
            .legacyVertexAttributes = true,
        },
        vk::PhysicalDeviceProvokingVertexFeaturesEXT{
            .provokingVertexLast = true,
        },
        vk::PhysicalDeviceVertexAttributeDivisorFeatures{
            .vertexAttributeInstanceRateDivisor = true,
        },
        vk::PhysicalDeviceMaintenance7FeaturesKHR{.maintenance7 = true},
        vk::PhysicalDeviceMaintenance8FeaturesKHR{
            .maintenance8 = true,
        },
        vk::PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT{
            .attachmentFeedbackLoopLayout = true,
        },
        vk::PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT{
            .attachmentFeedbackLoopDynamicState = true,
        },
        vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT{
            .shaderBufferFloat32AtomicMinMax =
                shader_atomic_float2_features.shaderBufferFloat32AtomicMinMax,
            .shaderImageFloat32AtomicMinMax =
                shader_atomic_float2_features.shaderImageFloat32AtomicMinMax,
        },
        vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR{
            .workgroupMemoryExplicitLayout =
                workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout,
            .workgroupMemoryExplicitLayoutScalarBlockLayout =
                workgroup_memory_explicit_layout_features
                    .workgroupMemoryExplicitLayoutScalarBlockLayout,
            .workgroupMemoryExplicitLayout16BitAccess =
                workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout16BitAccess,
        },
        vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT{
            .image2DViewOf3D = image_2d_view_of_3d_features.image2DViewOf3D,
            .sampler2DViewOf3D = image_2d_view_of_3d_features.sampler2DViewOf3D,
        },
        vk::PhysicalDeviceImageViewMinLodFeaturesEXT{
            .minLod = true,
        },
        vk::PhysicalDeviceShaderClockFeaturesKHR{
            .shaderSubgroupClock = shader_clock_features.shaderSubgroupClock,
        },
#if !defined(LUMEN_GEN4_NATIVE_METAL)
        vk::PhysicalDevice16BitStorageFeatures{
            .storageBuffer16BitAccess = vk11_features.storageBuffer16BitAccess,
            .uniformAndStorageBuffer16BitAccess = vk11_features.uniformAndStorageBuffer16BitAccess,
        },
        vk::PhysicalDeviceShaderDrawParametersFeatures{
            .shaderDrawParameters = vk11_features.shaderDrawParameters,
        },
        vk::PhysicalDeviceTimelineSemaphoreFeatures{.timelineSemaphore = ext_timeline},
        vk::PhysicalDeviceBufferDeviceAddressFeatures{.bufferDeviceAddress = ext_bda},
        vk::PhysicalDevice8BitStorageFeatures{
            .storageBuffer8BitAccess = vk12_features.storageBuffer8BitAccess,
            .uniformAndStorageBuffer8BitAccess = vk12_features.uniformAndStorageBuffer8BitAccess,
        },
        vk::PhysicalDeviceShaderFloat16Int8Features{
            .shaderFloat16 = vk12_features.shaderFloat16,
            .shaderInt8 = vk12_features.shaderInt8,
        },
        vk::PhysicalDeviceScalarBlockLayoutFeatures{.scalarBlockLayout = ext_scalar},
        vk::PhysicalDeviceUniformBufferStandardLayoutFeatures{
            .uniformBufferStandardLayout = ext_ubo_std,
        },
        vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures{
            .separateDepthStencilLayouts = ext_sep_ds,
        },
        vk::PhysicalDeviceHostQueryResetFeatures{.hostQueryReset = ext_query_reset},
        vk::PhysicalDeviceShaderAtomicInt64Features{
            .shaderBufferInt64Atomics = vk12_features.shaderBufferInt64Atomics,
            .shaderSharedInt64Atomics = vk12_features.shaderSharedInt64Atomics,
        },
        vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures{
            .shaderDemoteToHelperInvocation = ext_demote,
        },
        vk::PhysicalDeviceSubgroupSizeControlFeatures{.subgroupSizeControl = ext_subgroup_size},
        vk::PhysicalDeviceImageRobustnessFeatures{.robustImageAccess = ext_image_robustness},
        vk::PhysicalDeviceMaintenance4Features{.maintenance4 = ext_maintenance4},
#endif
    };

#if defined(LUMEN_GEN4_NATIVE_METAL)
    device_chain.unlink<vk::PhysicalDeviceVulkan13Features>();
#else
    device_chain.unlink<vk::PhysicalDeviceDynamicRenderingFeatures>();
    device_chain.unlink<vk::PhysicalDeviceSynchronization2Features>();
    device_chain.unlink<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
    device_chain.unlink<vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT>();
    // Mid-range tier: the promoted features travel in their extension structs instead of the
    // core 1.1/1.2/1.3 structs, and only for extensions that were enabled.
    if (tier.below_12) {
        device_chain.unlink<vk::PhysicalDeviceVulkan11Features>();
        device_chain.unlink<vk::PhysicalDeviceVulkan12Features>();
    } else {
        device_chain.unlink<vk::PhysicalDevice16BitStorageFeatures>();
        device_chain.unlink<vk::PhysicalDeviceShaderDrawParametersFeatures>();
    }
    if (tier.below_13) {
        device_chain.unlink<vk::PhysicalDeviceVulkan13Features>();
        if (ext_dynamic_rendering) device_chain.relink<vk::PhysicalDeviceDynamicRenderingFeatures>();
        if (ext_sync2) device_chain.relink<vk::PhysicalDeviceSynchronization2Features>();
        if (tier.extended_dynamic_state) {
            device_chain.relink<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
        }
        if (tier.extended_dynamic_state2) {
            device_chain.relink<vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT>();
        }
    }
    if (!ext_timeline) device_chain.unlink<vk::PhysicalDeviceTimelineSemaphoreFeatures>();
    if (!ext_bda) device_chain.unlink<vk::PhysicalDeviceBufferDeviceAddressFeatures>();
    if (!ext_8bit) device_chain.unlink<vk::PhysicalDevice8BitStorageFeatures>();
    if (!ext_f16i8) device_chain.unlink<vk::PhysicalDeviceShaderFloat16Int8Features>();
    if (!ext_scalar) device_chain.unlink<vk::PhysicalDeviceScalarBlockLayoutFeatures>();
    if (!ext_ubo_std) device_chain.unlink<vk::PhysicalDeviceUniformBufferStandardLayoutFeatures>();
    if (!ext_sep_ds) device_chain.unlink<vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures>();
    if (!ext_query_reset) device_chain.unlink<vk::PhysicalDeviceHostQueryResetFeatures>();
    if (!ext_atomic64) device_chain.unlink<vk::PhysicalDeviceShaderAtomicInt64Features>();
    if (!ext_demote) device_chain.unlink<vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures>();
    if (!ext_subgroup_size) device_chain.unlink<vk::PhysicalDeviceSubgroupSizeControlFeatures>();
    if (!ext_image_robustness) device_chain.unlink<vk::PhysicalDeviceImageRobustnessFeatures>();
    if (!ext_maintenance4) device_chain.unlink<vk::PhysicalDeviceMaintenance4Features>();
    if (tier.below_13) {
        // Storage images are declared StorageImageRead/WriteWithoutFormat. Only Vulkan 1.3 (or
        // VK_KHR_format_feature_flags2) makes that legal without these two core features.
        auto& core_features = device_chain.get<vk::PhysicalDeviceFeatures2>().features;
        core_features.shaderStorageImageReadWithoutFormat =
            features.shaderStorageImageReadWithoutFormat;
        core_features.shaderStorageImageWriteWithoutFormat =
            features.shaderStorageImageWriteWithoutFormat;
        if (!tier.below_12) {
            // A 1.2 device exports ViewportIndex from vertex shaders through this core bit.
            device_chain.get<vk::PhysicalDeviceVulkan12Features>().shaderOutputViewportIndex =
                vk12_features.shaderOutputViewportIndex;
        }
    }
#endif
    if (!custom_border_color) {
        device_chain.unlink<vk::PhysicalDeviceCustomBorderColorFeaturesEXT>();
    }
    if (!dynamic_state_3) {
        device_chain.unlink<vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT>();
    }
    if (!depth_clip_control) {
        device_chain.unlink<vk::PhysicalDeviceDepthClipControlFeaturesEXT>();
    }
    if (!depth_clip_enable) {
        device_chain.unlink<vk::PhysicalDeviceDepthClipEnableFeaturesEXT>();
    }
    if (!robustness2) {
        device_chain.unlink<vk::PhysicalDeviceRobustness2FeaturesEXT>();
    }
    if (!vertex_input_dynamic_state) {
        device_chain.unlink<vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT>();
    }
    if (!list_restart) {
        device_chain.unlink<vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT>();
    }
    if (!fragment_shader_barycentric) {
        device_chain.unlink<vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR>();
    }
    if (!legacy_vertex_attributes) {
        device_chain.unlink<vk::PhysicalDeviceLegacyVertexAttributesFeaturesEXT>();
    }
    if (!provoking_vertex) {
        device_chain.unlink<vk::PhysicalDeviceProvokingVertexFeaturesEXT>();
    }
    if (!vertex_attribute_divisor) {
        device_chain.unlink<vk::PhysicalDeviceVertexAttributeDivisorFeatures>();
    }
    if (!separate_depth_stencil_attachment_access) {
        device_chain.unlink<vk::PhysicalDeviceMaintenance7FeaturesKHR>();
    }
    if (!maintenance_8) {
        device_chain.unlink<vk::PhysicalDeviceMaintenance8FeaturesKHR>();
    }
    if (!attachment_feedback_loop) {
        device_chain.unlink<vk::PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT>();
        device_chain.unlink<vk::PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT>();
    }
    if (!shader_atomic_float2) {
        device_chain.unlink<vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT>();
    }
    if (!workgroup_memory_explicit_layout) {
        device_chain.unlink<vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR>();
    }
    if (!image_2d_view_of_3d) {
        device_chain.unlink<vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT>();
    }
    if (!image_view_min_lod) {
        device_chain.unlink<vk::PhysicalDeviceImageViewMinLodFeaturesEXT>();
    }
    if (!shader_clock) {
        device_chain.unlink<vk::PhysicalDeviceShaderClockFeaturesKHR>();
    }

    auto [device_result, dev] = physical_device.createDeviceUnique(device_chain.get());
    CheckVulkanStartupResult(device_result, "create the graphics device");
    device = std::move(dev);

    VULKAN_HPP_DEFAULT_DISPATCHER.init(*device);
    AliasCoreEntryPoints();


    // Audit the commands consumed by this renderer, including promoted extensions.
    // Run immediately after init(*device) so failures surface at startup, not at
    // the first draw call.  If any mandatory slot is null the renderer cannot
    // proceed; log every slot so the complete state is captured in one message.
#ifndef NDEBUG
    {
        struct SlotCheck {
            const char* name;
            const void* slot;  // address stored in the dispatcher
            bool required;
        };
        auto gdpa = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;
        VkDevice raw_device = static_cast<VkDevice>(*device);

        // Probe each function via GDPA so we can compare direct vs. Vulkan-Hpp slot.
#define PROBE_IF(fn, needed)                                                 \
        {                                                                    \
            #fn,                                                             \
            reinterpret_cast<const void*>(VULKAN_HPP_DEFAULT_DISPATCHER.fn),\
            needed                                                           \
        }
#define PROBE(fn) PROBE_IF(fn, true)
        // On the mid-range tier these slots stay empty when the driver lacks the extension;
        // the renderer then takes the render-pass / baked-state paths instead.
        const bool dynamic_rendering_needed =
            !UsingMidRangeTier() || GetDeviceTier().dynamic_rendering;
        const bool dynamic_state_needed =
            !UsingMidRangeTier() || GetDeviceTier().extended_dynamic_state;
        const SlotCheck checks[] = {
            PROBE_IF(vkCmdBindVertexBuffers2, dynamic_state_needed),
            PROBE(vkCmdPipelineBarrier2),
            PROBE_IF(vkCmdBeginRendering, dynamic_rendering_needed),
            PROBE_IF(vkCmdEndRendering, dynamic_rendering_needed),
            PROBE(vkGetBufferDeviceAddress),
            PROBE(vkQueueSubmit),
            PROBE(vkCmdCopyImageToBuffer),
            PROBE(vkCmdCopyBufferToImage),
            PROBE(vkCmdCopyBuffer),
        };
#undef PROBE
#undef PROBE_IF

        bool any_null = false;
        LOG_INFO(Render_Vulkan,
                 "VK-HPP dispatch audit: dispatcher={} device={}",
                 fmt::ptr(&VULKAN_HPP_DEFAULT_DISPATCHER),
                 fmt::ptr(raw_device));
        for (const auto& c : checks) {
            auto direct = gdpa ? gdpa(raw_device, c.name) : nullptr;
            LOG_INFO(Render_Vulkan,
                     "  {:40s} hpp={} direct={}{}",
                     c.name,
                     fmt::ptr(c.slot),
                     fmt::ptr(direct),
                     (c.required && !c.slot) ? " <-- NULL MANDATORY SLOT" : "");
            if (c.required && !c.slot)
                any_null = true;
        }
        ASSERT_MSG(!any_null,
                   "One or more mandatory renderer dispatcher slots are null "
                   "immediately after init(*device). Renderer cannot start.");
    }
#endif


    graphics_queue = device->getQueue(queue_family_index, 0);
    present_queue = device->getQueue(queue_family_index, 0);

    if (calibrated_timestamps) {
        const auto [time_domains_result, time_domains] =
            physical_device.getCalibrateableTimeDomainsEXT();
        if (time_domains_result == vk::Result::eSuccess) {
#if _WIN64
            const bool has_host_time_domain =
                std::find(time_domains.cbegin(), time_domains.cend(),
                          vk::TimeDomainEXT::eQueryPerformanceCounter) != time_domains.cend();
#elif __linux__
            const bool has_host_time_domain =
                std::find(time_domains.cbegin(), time_domains.cend(),
                          vk::TimeDomainEXT::eClockMonotonicRaw) != time_domains.cend();
#else
            // Tracy limitation means only Windows and Linux can use host time domain.
            // https://github.com/shadps4-emu/tracy/blob/c6d779d78508514102fbe1b8eb28bda10d95bb2a/public/tracy/TracyVulkan.hpp#L384-L389
            const bool has_host_time_domain = false;
#endif
            if (has_host_time_domain) {
                static constexpr std::string_view context_name{"vk_rasterizer"};
                profiler_context = TracyVkContextHostCalibrated(
                    *instance, physical_device, *device,
                    VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr,
                    VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr);
                TracyVkContextName(profiler_context, context_name.data(), context_name.size());
            }
        } else {
            LOG_WARNING(Render_Vulkan, "Could not query calibrated time domains for profiling: {}",
                        vk::to_string(time_domains_result));
        }
    }

    CreateAllocator();

    // Mid-range tier: without dynamic rendering every pass goes through cached render passes.
    if (!GetDeviceTier().dynamic_rendering) {
        render_pass_cache = std::make_unique<RenderPassCache>(*device, properties.limits);
    }
}

void Instance::CreateAllocator() {
    const VmaVulkanFunctions functions = {
        .vkGetInstanceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr,
    };

    const VmaAllocatorCreateInfo allocator_info = {
        .flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
        .physicalDevice = physical_device,
        .device = *device,
        .preferredLargeHeapBlockSize = PreferredVmaLargeHeapBlockSize(IsIntegrated()),
        .pVulkanFunctions = &functions,
        .instance = *instance,
        // The device's own version on the mid-range tier, so VMA uses the KHR entry points.
        .vulkanApiVersion =
            UsingMidRangeTier() ? GetDeviceTier().api_version : TargetVulkanApiVersion,
    };

    const VkResult result = vmaCreateAllocator(&allocator_info, &allocator);
    CheckVulkanStartupResult(vk::Result{result}, "initialize the graphics memory allocator");
}

void Instance::CollectDeviceParameters() {
#if !defined(LUMEN_GEN4_NATIVE_METAL)
    // Mid-range tier: the driver properties struct is core 1.2; a 1.1 driver reports it only
    // through VK_KHR_driver_properties.
    if (properties.apiVersion < VK_API_VERSION_1_2 &&
        !HasExtension(available_extensions, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)) {
        driver_id = vk::DriverId{};
        vendor_name = "Unknown";
    } else
#endif
    {
        const vk::StructureChain property_chain =
            physical_device.getProperties2<vk::PhysicalDeviceProperties2,
                                           vk::PhysicalDeviceDriverProperties>();
        const vk::PhysicalDeviceDriverProperties driver =
            property_chain.get<vk::PhysicalDeviceDriverProperties>();

        driver_id = driver.driverID;
        vendor_name = driver.driverName.data();
    }

    const std::string model_name{GetModelName()};
    const std::string driver_version = GetDriverVersionName();
    const std::string driver_name = fmt::format("{} {}", vendor_name, driver_version);
    const std::string api_version = GetReadableVersion(properties.apiVersion);
    const std::string extensions = fmt::format("{}", fmt::join(available_extensions, ", "));

    LOG_INFO(Render_Vulkan, "GPU_Vendor: {}", vendor_name);
    LOG_INFO(Render_Vulkan, "GPU_Model: {}", model_name);
    LOG_INFO(Render_Vulkan, "GPU_Integrated: {}", IsIntegrated() ? "Yes" : "No");
    LOG_INFO(Render_Vulkan, "GPU_Vulkan_Driver: {}", driver_name);
    LOG_INFO(Render_Vulkan, "GPU_Vulkan_Version: {}", api_version);
    LOG_INFO(Render_Vulkan, "GPU_Vulkan_Extensions: {}", extensions);
}

void Instance::CollectPhysicalMemoryInfo() {
    vk::PhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    vk::PhysicalDeviceMemoryProperties2 props = {
        .pNext = supports_memory_budget ? &budget : nullptr,
    };
    physical_device.getMemoryProperties2(&props);
    const auto& memory_props = props.memoryProperties;
    const size_t num_props = memory_props.memoryHeapCount;
    total_memory_budget = 0;
    for (size_t i = 0; i < num_props; ++i) {
        const bool is_device_local =
            (memory_props.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) !=
            vk::MemoryHeapFlags{};
        if (!IsIntegrated() && !is_device_local) {
            // Ignore non-device local memory on discrete GPUs.
            continue;
        }
        valid_heaps.push_back(i);
        if (supports_memory_budget) {
            total_memory_budget += budget.heapBudget[i];
            continue;
        }
        // If memory budget is not supported, use the size of the heap as the budget.
        total_memory_budget += memory_props.memoryHeaps[i].size;
    }
    total_memory_budget = ApplyDeviceMemoryBudgetReserve(total_memory_budget, IsIntegrated());
}

void Instance::CollectImageFormatInfo() {
    // Check for block texel view support using basic image format info.
    const vk::PhysicalDeviceImageFormatInfo2 block_texel_view_info{
        .format = vk::Format::eBc1RgbaUnormBlock,
        .type = vk::ImageType::e2D,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = vk::ImageUsageFlagBits::eSampled,
        .flags = vk::ImageCreateFlagBits::eBlockTexelViewCompatible,
    };
    const auto block_texel_view_props =
        physical_device.getImageFormatProperties2(block_texel_view_info);
    supports_block_texel_view = block_texel_view_props.result == vk::Result::eSuccess;
    LOG_INFO(Render_Vulkan, "Block Texel View support: {}",
             supports_block_texel_view ? "Yes" : "No");

#ifdef ENABLE_LUMEN_HOST_RUNTIME
    // Remaining checks only produce diagnostics. Some Turnip format-property paths block when
    // reached through Box64, while format support is already cached for renderer decisions.
    return;
#endif

    // Check and log format support details.
    for (const auto& format : LiverpoolToVK::SurfaceFormats()) {
        if (!IsFormatSupported(format.vk_format, format.flags)) {
            LOG_WARNING(Render_Vulkan,
                        "Surface format data_format={}, number_format={} is not fully supported "
                        "(vk_format={}, missing features={})",
                        static_cast<u32>(format.data_format),
                        static_cast<u32>(format.number_format), vk::to_string(format.vk_format),
                        vk::to_string(format.flags & ~GetFormatFeatureFlags(format.vk_format)));
        }
    }
    for (const auto& format : LiverpoolToVK::DepthFormats()) {
        if (!IsFormatSupported(format.vk_format, format.flags)) {
            LOG_WARNING(Render_Vulkan,
                        "Depth format z_format={}, stencil_format={} is not fully supported "
                        "(vk_format={}, missing features={})",
                        static_cast<u32>(format.z_format), static_cast<u32>(format.stencil_format),
                        vk::to_string(format.vk_format),
                        vk::to_string(format.flags & ~GetFormatFeatureFlags(format.vk_format)));
        }
    }
}

void Instance::CollectToolingInfo() const {
#ifdef ENABLE_LUMEN_HOST_RUNTIME
    // Turnip's tool-properties query can block indefinitely through Box64. Tool metadata is
    // diagnostic-only and is not required for device creation or rendering.
    return;
#endif
    if (driver_id == vk::DriverId::eAmdProprietary ||
        driver_id == vk::DriverId::eIntelProprietaryWindows) {
        // AMD: Causes issues with Reshade.
        // Intel: Causes crash on start.
        return;
    }
    if (UsingMidRangeTier()) {
        // vkGetPhysicalDeviceToolProperties is core 1.3; below that it may be a null entry point.
        // The tool list is diagnostic only.
        return;
    }
    const auto [tools_result, tools] = physical_device.getToolProperties();
    if (tools_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "Could not get Vulkan tool properties: {}",
                  vk::to_string(tools_result));
        return;
    }
    for (const vk::PhysicalDeviceToolProperties& tool : tools) {
        const std::string_view name = tool.name;
        LOG_INFO(Render_Vulkan, "Attached debugging tool: {}", name);
    }
}

u64 Instance::GetDeviceMemoryUsage() const {
    vk::PhysicalDeviceMemoryBudgetPropertiesEXT memory_budget_props{};
    vk::PhysicalDeviceMemoryProperties2 props = {
        .pNext = &memory_budget_props,
    };
    physical_device.getMemoryProperties2(&props);

    u64 total_usage = 0;
    for (const size_t heap : valid_heaps) {
        total_usage += memory_budget_props.heapUsage[heap];
    }
    return total_usage;
}

vk::FormatFeatureFlags2 Instance::GetFormatFeatureFlags(vk::Format format) const {
    const auto it = format_properties.find(format);
    if (it == format_properties.end()) {
        UNIMPLEMENTED_MSG("Properties of format {} have not been queried.", vk::to_string(format));
    }

    return it->second.optimalTilingFeatures | it->second.bufferFeatures;
}

bool Instance::IsFormatSupported(const vk::Format format,
                                 const vk::FormatFeatureFlags2 flags) const {
    if (format == vk::Format::eUndefined) [[unlikely]] {
        return true;
    }
    return (GetFormatFeatureFlags(format) & flags) == flags;
}

bool Instance::NeedsBcDecode(const vk::Format format) const {
    if (!VideoCore::BcFormats::IsBc(format)) {
        return false;
    }
    static const int forced = [] {
        const char* value = std::getenv("LUMEN_BC_DECODE");
        return value ? (value[0] == '1' ? 1 : 0) : -1;
    }();
    if (forced >= 0) {
        return forced == 1;
    }
    return !IsFormatSupported(format, vk::FormatFeatureFlagBits2::eSampledImage);
}

vk::Format Instance::GetSupportedFormat(const vk::Format format,
                                        const vk::FormatFeatureFlags2 flags) const {
    // BCn without sampling support: images and views use the uncompressed twin the texture cache
    // decodes into (texture_cache/bc_decoder.cpp).
    if (NeedsBcDecode(format)) [[unlikely]] {
        return VideoCore::BcFormats::DecodedFormat(format);
    }
    if (!IsFormatSupported(format, flags)) [[unlikely]] {
        switch (format) {
        case vk::Format::eD16UnormS8Uint:
            if (IsFormatSupported(vk::Format::eD24UnormS8Uint, flags)) {
                return vk::Format::eD24UnormS8Uint;
            }
            if (IsFormatSupported(vk::Format::eD32SfloatS8Uint, flags)) {
                return vk::Format::eD32SfloatS8Uint;
            }
            break;
        case vk::Format::eR8Srgb:
            if (IsFormatSupported(vk::Format::eR8Unorm, flags)) {
                return vk::Format::eR8Unorm;
            }
            break;
        default:
            break;
        }
    }
    return format;
}

} // namespace Vulkan
