// Copyright (C) 2026 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "astc_bc3_policy.h"

namespace gfxstream {
namespace host {
namespace vk {

bool isAstcLdrSrgb(VkFormat format) {
    switch (format) {
        case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
        case VK_FORMAT_ASTC_5x4_SRGB_BLOCK:
        case VK_FORMAT_ASTC_5x5_SRGB_BLOCK:
        case VK_FORMAT_ASTC_6x5_SRGB_BLOCK:
        case VK_FORMAT_ASTC_6x6_SRGB_BLOCK:
        case VK_FORMAT_ASTC_8x5_SRGB_BLOCK:
        case VK_FORMAT_ASTC_8x6_SRGB_BLOCK:
        case VK_FORMAT_ASTC_8x8_SRGB_BLOCK:
        case VK_FORMAT_ASTC_10x5_SRGB_BLOCK:
        case VK_FORMAT_ASTC_10x6_SRGB_BLOCK:
        case VK_FORMAT_ASTC_10x8_SRGB_BLOCK:
        case VK_FORMAT_ASTC_10x10_SRGB_BLOCK:
        case VK_FORMAT_ASTC_12x10_SRGB_BLOCK:
        case VK_FORMAT_ASTC_12x12_SRGB_BLOCK:
            return true;
        default:
            return false;
    }
}

bool isAstcLdrUnorm(VkFormat format) {
    switch (format) {
        case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_5x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_5x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_6x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_6x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_8x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_8x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_8x8_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x8_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x10_UNORM_BLOCK:
        case VK_FORMAT_ASTC_12x10_UNORM_BLOCK:
        case VK_FORMAT_ASTC_12x12_UNORM_BLOCK:
            return true;
        default:
            return false;
    }
}

VkExtent2D astcBlockExtent(VkFormat format) {
    switch (format) {
        case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
            return {4, 4};
        case VK_FORMAT_ASTC_5x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_5x4_SRGB_BLOCK:
            return {5, 4};
        case VK_FORMAT_ASTC_5x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_5x5_SRGB_BLOCK:
            return {5, 5};
        case VK_FORMAT_ASTC_6x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_6x5_SRGB_BLOCK:
            return {6, 5};
        case VK_FORMAT_ASTC_6x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_6x6_SRGB_BLOCK:
            return {6, 6};
        case VK_FORMAT_ASTC_8x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_8x5_SRGB_BLOCK:
            return {8, 5};
        case VK_FORMAT_ASTC_8x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_8x6_SRGB_BLOCK:
            return {8, 6};
        case VK_FORMAT_ASTC_8x8_UNORM_BLOCK:
        case VK_FORMAT_ASTC_8x8_SRGB_BLOCK:
            return {8, 8};
        case VK_FORMAT_ASTC_10x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x5_SRGB_BLOCK:
            return {10, 5};
        case VK_FORMAT_ASTC_10x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x6_SRGB_BLOCK:
            return {10, 6};
        case VK_FORMAT_ASTC_10x8_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x8_SRGB_BLOCK:
            return {10, 8};
        case VK_FORMAT_ASTC_10x10_UNORM_BLOCK:
        case VK_FORMAT_ASTC_10x10_SRGB_BLOCK:
            return {10, 10};
        case VK_FORMAT_ASTC_12x10_UNORM_BLOCK:
        case VK_FORMAT_ASTC_12x10_SRGB_BLOCK:
            return {12, 10};
        case VK_FORMAT_ASTC_12x12_UNORM_BLOCK:
        case VK_FORMAT_ASTC_12x12_SRGB_BLOCK:
            return {12, 12};
        default:
            return {0, 0};
    }
}

AstcOutput astcBc3ModeOutput(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            break;
        case AstcBc3Mode::ColorOnly:
            return AstcOutput::Bc3;
        case AstcBc3Mode::Bc7:
            return AstcOutput::Bc7;
    }
    return AstcOutput::Rgba8;
}

VkFormat astcOutputFormat(VkFormat format, AstcOutput output) {
    if (isAstcLdrSrgb(format)) {
        if (output == AstcOutput::Bc3) return VK_FORMAT_BC3_SRGB_BLOCK;
        if (output == AstcOutput::Bc7) return VK_FORMAT_BC7_SRGB_BLOCK;
        return VK_FORMAT_R8G8B8A8_SRGB;
    }
    if (isAstcLdrUnorm(format)) {
        return output == AstcOutput::Bc7 ? VK_FORMAT_BC7_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
    }
    return format;
}

std::vector<VkFormat> astcBc3OutputFormats(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            break;
        case AstcBc3Mode::ColorOnly:
            return {VK_FORMAT_BC3_SRGB_BLOCK};
        case AstcBc3Mode::Bc7:
            return {VK_FORMAT_BC7_SRGB_BLOCK, VK_FORMAT_BC7_UNORM_BLOCK};
    }
    return {};
}

// Whether the formats that the guest lists for views are only the UNORM and SRGB formats with
// the block size of `format`.
static bool listsOnlyAstcVariants(const VkImageFormatListCreateInfo& list, VkFormat format) {
    const VkExtent2D block = astcBlockExtent(format);
    for (uint32_t i = 0; i < list.viewFormatCount; ++i) {
        const VkExtent2D view = astcBlockExtent(list.pViewFormats[i]);
        if (view.width == 0 || view.width != block.width || view.height != block.height) {
            return false;
        }
    }
    return true;
}

AstcBc3ImageDesc astcBc3ImageDesc(const VkImageCreateInfo& createInfo) {
    AstcBc3ImageDesc desc;
    desc.format = createInfo.format;
    desc.imageType = createInfo.imageType;
    desc.extent = createInfo.extent;
    desc.mipLevels = createInfo.mipLevels;
    desc.arrayLayers = createInfo.arrayLayers;
    desc.samples = createInfo.samples;
    desc.tiling = createInfo.tiling;
    desc.usage = createInfo.usage;
    desc.flags = createInfo.flags;
    for (auto* s = static_cast<const VkBaseInStructure*>(createInfo.pNext); s; s = s->pNext) {
        if (s->sType != VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO ||
            !listsOnlyAstcVariants(*reinterpret_cast<const VkImageFormatListCreateInfo*>(s),
                                   createInfo.format)) {
            desc.hasCreateChain = true;
            break;
        }
    }
    return desc;
}

AstcBc3Decision decideAstcBc3(AstcBc3Mode mode, const AstcBc3ImageDesc& image,
                             const VkImageFormatProperties* hostBc, bool hasDispatchBase) {
    auto keepRgba8 = [](AstcBc3Reason reason) {
        return AstcBc3Decision{AstcOutput::Rgba8, reason};
    };
    if (!isAstcLdr(image.format)) return keepRgba8(AstcBc3Reason::NotAstc);
    if (mode == AstcBc3Mode::Off) return keepRgba8(AstcBc3Reason::ModeOff);
    // UNORM can contain independent data channels (normals or masks) that BC3 loses.
    if (!astcBc3PossibleForFormat(mode, image.format)) {
        return keepRgba8(mode == AstcBc3Mode::Bc7 ? AstcBc3Reason::UnormSmallBlock
                                                  : AstcBc3Reason::UnormFormat);
    }
    // The compressed image's decompression storage view is one compatible 2D layer.
    if (image.imageType != VK_IMAGE_TYPE_2D) return keepRgba8(AstcBc3Reason::NotImage2D);
    if (image.arrayLayers != 1) return keepRgba8(AstcBc3Reason::MultiLayer);
    const VkImageCreateFlags allowedFlags =
        mode == AstcBc3Mode::Bc7 ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
    if (image.flags & ~allowedFlags) return keepRgba8(AstcBc3Reason::Flags);
    if (image.hasCreateChain) return keepRgba8(AstcBc3Reason::CreateChain);
    constexpr VkImageUsageFlags kPlainUsage = VK_IMAGE_USAGE_SAMPLED_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!(image.usage & VK_IMAGE_USAGE_SAMPLED_BIT) || (image.usage & ~kPlainUsage)) {
        return keepRgba8(AstcBc3Reason::Usage);
    }
    if (image.tiling != VK_IMAGE_TILING_OPTIMAL) return keepRgba8(AstcBc3Reason::Tiling);
    if (image.samples != VK_SAMPLE_COUNT_1_BIT) return keepRgba8(AstcBc3Reason::Samples);
    if (!hasDispatchBase) return keepRgba8(AstcBc3Reason::NoDispatchBase);
    if (mode == AstcBc3Mode::Bc7 &&
        uint64_t{image.extent.width} * image.extent.height > kAstcBc7MaxTexels) {
        return keepRgba8(AstcBc3Reason::TooLarge);
    }
    if (hostBc &&
        (image.extent.width > hostBc->maxExtent.width ||
         image.extent.height > hostBc->maxExtent.height ||
         image.extent.depth > hostBc->maxExtent.depth || image.mipLevels > hostBc->maxMipLevels ||
         image.arrayLayers > hostBc->maxArrayLayers || !(hostBc->sampleCounts & image.samples))) {
        return keepRgba8(AstcBc3Reason::HostImageLimits);
    }
    return {astcBc3ModeOutput(mode), isAstcLdrSrgb(image.format) ? AstcBc3Reason::Transcoded
                                                                 : AstcBc3Reason::TranscodedUnorm};
}

bool astcBc3PossibleForFormat(AstcBc3Mode mode, VkFormat format) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return false;
        case AstcBc3Mode::ColorOnly:
            return isAstcLdrSrgb(format);
        case AstcBc3Mode::Bc7: {
            // Every ASTC block has 128 bits, so its area gives the bits per texel.
            const VkExtent2D block = astcBlockExtent(format);
            return isAstcLdrSrgb(format) || block.width * block.height >= 6 * 6;
        }
    }
    return false;
}

const char* astcBc3FormatName(AstcBc3Mode mode) {
    return mode == AstcBc3Mode::Bc7 ? "BC7" : "BC3_SRGB";
}

const char* string_AstcBc3Mode(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return "0 (off)";
        case AstcBc3Mode::ColorOnly:
            return "2 (only SRGB colour textures that are safe as BC3, the rest RGBA8)";
        case AstcBc3Mode::Bc7:
            return "3 (SRGB colour textures and UNORM ones with blocks of 6x6 / 8x5 and larger as "
                   "BC7, the rest RGBA8)";
    }
    return "unknown";
}

const char* string_AstcBc3Reason(AstcBc3Reason reason) {
    switch (reason) {
        case AstcBc3Reason::NotAstc:
            return "not ASTC, own decoder";
        case AstcBc3Reason::ModeOff:
            return "ASTC BC3 mode 0";
        case AstcBc3Reason::Transcoded:
            return "SRGB colour texture, 2D, one layer, plain sampled";
        case AstcBc3Reason::TranscodedUnorm:
            return "UNORM with large blocks, 2D, one layer, plain sampled";
        case AstcBc3Reason::UnormFormat:
            return "UNORM, may hold data";
        case AstcBc3Reason::UnormSmallBlock:
            return "UNORM with small blocks, may hold precise data";
        case AstcBc3Reason::NotImage2D:
            return "1D or 3D image";
        case AstcBc3Reason::MultiLayer:
            return "more than one array layer";
        case AstcBc3Reason::Flags:
            return "has create flags";
        case AstcBc3Reason::CreateChain:
            return "has chained image requirements";
        case AstcBc3Reason::Usage:
            return "not a plain sampled image";
        case AstcBc3Reason::Tiling:
            return "not optimal tiling";
        case AstcBc3Reason::Samples:
            return "multisampled";
        case AstcBc3Reason::NoDispatchBase:
            return "the device has no vkCmdDispatchBase";
        case AstcBc3Reason::TooLarge:
            return "more than 4096x4096 texels, would take too long as BC7";
        case AstcBc3Reason::HostImageLimits:
            return "outside the host BC image limits";
    }
    return "unknown";
}

bool parseAstcBc3Mode(const std::string& value, AstcBc3Mode* mode) {
    if (value == "0") {
        *mode = AstcBc3Mode::Off;
        return true;
    }
    if (value == "2") {
        *mode = AstcBc3Mode::ColorOnly;
        return true;
    }
    if (value == "3") {
        *mode = AstcBc3Mode::Bc7;
        return true;
    }
    *mode = AstcBc3Mode::Off;
    return false;
}

AstcBc3Setting astcBc3SettingFromEnv(const std::string& value) {
    AstcBc3Setting setting;
    setting.value = value;
    if (value.empty()) {
        setting.mode = kAstcBc3DefaultMode;
        setting.source = AstcBc3ModeSource::Default;
    } else if (parseAstcBc3Mode(value, &setting.mode)) {
        setting.source = AstcBc3ModeSource::Env;
    } else {
        // Unknown: the old behaviour, not the default. Whoever set it meant something other
        // than the default, and 0 is the path every build before the default ran.
        setting.mode = AstcBc3Mode::Off;
        setting.source = AstcBc3ModeSource::EnvUnknown;
    }
    return setting;
}

std::string astcBc3ConfigBlocker(AstcBc3Mode mode, bool gpuAstcEmulation, bool vulkanSnapshots) {
    if (mode == AstcBc3Mode::Off) return "";
    if (!gpuAstcEmulation) return "ASTC is not emulated on the GPU";
    if (vulkanSnapshots) return "VulkanSnapshots is on (snapshots cannot hold BC images)";
    return "";
}

AstcBc3Mode resolveAstcBc3Mode(const AstcBc3Setting& setting, bool gpuAstcEmulation,
                               bool vulkanSnapshots,
                               const std::function<std::string()>& hostMissing,
                               std::string* blocker, bool* hostRefused) {
    *blocker = astcBc3ConfigBlocker(setting.mode, gpuAstcEmulation, vulkanSnapshots);
    *hostRefused = false;
    if (setting.mode == AstcBc3Mode::Off) return AstcBc3Mode::Off;
    if (!blocker->empty()) return AstcBc3Mode::Off;
    const std::string missing = hostMissing ? hostMissing() : std::string("no host check");
    if (!missing.empty()) {
        *blocker = "this GPU lacks: " + missing;
        *hostRefused = true;
        return AstcBc3Mode::Off;
    }
    return setting.mode;
}

namespace {

// "2" for the mode's value in the line: string_AstcBc3Mode() starts with it.
const char* modeNumber(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return "0";
        case AstcBc3Mode::ColorOnly:
            return "2";
        case AstcBc3Mode::Bc7:
            return "3";
    }
    return "?";
}

}  // namespace

std::string astcBc3ModeLine(const AstcBc3Setting& setting, AstcBc3Mode used,
                            const std::string& blocker) {
    std::string line = "MAS: GPU ASTC emulation, ASTC BC3 mode ";
    line += string_AstcBc3Mode(used);
    switch (setting.source) {
        case AstcBc3ModeSource::Default:
            line += ", from the default (ANDROID_EMU_VK_ASTC_BC3 unset)";
            break;
        case AstcBc3ModeSource::Env:
            line += ", from ANDROID_EMU_VK_ASTC_BC3=" + setting.value;
            break;
        case AstcBc3ModeSource::EnvUnknown:
            line += ", ANDROID_EMU_VK_ASTC_BC3=" + setting.value +
                    " is not 0, 2 or 3 and is taken as 0";
            break;
    }
    if (!blocker.empty()) {
        line += std::string("; mode ") + modeNumber(setting.mode) + " not used: " + blocker;
    }
    return line;
}

std::string astcBc3MissingHostSupport(AstcBc3Mode mode, const AstcBc3HostCaps& caps) {
    if (mode == AstcBc3Mode::Off) return "";
    std::string missing;
    auto add = [&missing](const std::string& what) {
        if (!missing.empty()) missing += "; ";
        missing += what;
    };
    if (caps.instanceApiVersion < VK_API_VERSION_1_1 || caps.deviceApiVersion < VK_API_VERSION_1_1) {
        add("Vulkan 1.1 instance and device");
    }
    if (!caps.subgroupPropertiesKnown) {
        add("subgroup properties (vkGetPhysicalDeviceProperties2)");
    } else {
        if (caps.subgroupSize < 16) {
            add("subgroupSize >= 16 (have " + std::to_string(caps.subgroupSize) + ")");
        }
        if (!(caps.subgroupStages & VK_SHADER_STAGE_COMPUTE_BIT)) add("subgroups in compute");
        const struct {
            VkSubgroupFeatureFlags bit;
            const char* name;
        } ops[] = {{VK_SUBGROUP_FEATURE_BASIC_BIT, "basic"},
                   {VK_SUBGROUP_FEATURE_SHUFFLE_BIT, "shuffle"},
                   {VK_SUBGROUP_FEATURE_CLUSTERED_BIT, "clustered"}};
        for (const auto& op : ops) {
            if (!(caps.subgroupOperations & op.bit)) {
                add(std::string("subgroup ") + op.name + " operations");
            }
        }
    }
    // Not known: a driver without subgroup size control is an old one, and nothing says its
    // compute shaders get 16 lanes or more. Refused, it only costs memory (it was allowed
    // while =1 / =2 had to be set by hand).
    if (caps.minSubgroupSize == 0) {
        add("minSubgroupSize (Vulkan 1.3 or VK_EXT_subgroup_size_control)");
    } else if (caps.minSubgroupSize < 16) {
        add("compute subgroups of at least 16 lanes (minSubgroupSize " +
            std::to_string(caps.minSubgroupSize) + ")");
    }
    if (mode == AstcBc3Mode::Bc7 && caps.maxSubgroupSize > 64) {
        add("compute subgroups of at most 64 lanes (maxSubgroupSize " +
            std::to_string(caps.maxSubgroupSize) + ")");
    }
    if (!caps.textureCompressionBC) add("textureCompressionBC");
    // BLIT_SRC: the guest is told ASTC can be blitted from (with BC possible, the reported
    // features are the intersection of the RGBA8 and the BC ones), and a blit reads the output
    // image. The spec makes all of these mandatory for BC formats when textureCompressionBC is
    // reported, so this only refuses drivers that break that.
    constexpr VkFormatFeatureFlags kBcFeatures =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    const std::string name = astcBc3FormatName(mode);
    if ((caps.bcFeatures & kBcFeatures) != kBcFeatures) {
        add(name + " sampled, filtered, blitted from and copied");
    }
    if (!caps.bcImage) add(name + " storage + block texel view images");
    if (!(caps.rgba32uiFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
        add("R32G32B32A32_UINT storage images");
    }
    return missing;
}

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
