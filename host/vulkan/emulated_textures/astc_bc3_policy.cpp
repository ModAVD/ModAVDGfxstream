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

namespace {

uint64_t roundUp(uint64_t x, uint64_t multiple) { return (x + multiple - 1) / multiple * multiple; }

}  // namespace

bool astcBc3BlocksInsideAstcGrid(VkExtent3D extent, uint32_t mipLevels, VkExtent2D astcBlock) {
    if (astcBlock.width == 0 || astcBlock.height == 0) return false;
    const uint32_t levels = mipLevels < 32 ? mipLevels : 32;
    for (uint32_t i = 0; i < levels; ++i) {
        const uint64_t w = extent.width >> i ? extent.width >> i : 1;
        const uint64_t h = extent.height >> i ? extent.height >> i : 1;
        if (roundUp(w, 4) > roundUp(w, astcBlock.width)) return false;
        if (roundUp(h, 4) > roundUp(h, astcBlock.height)) return false;
    }
    return true;
}

VkFormat astcOutputFormat(VkFormat format, bool bc3) {
    if (isAstcLdrSrgb(format)) return bc3 ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_R8G8B8A8_SRGB;
    if (isAstcLdrUnorm(format)) return bc3 ? VK_FORMAT_BC3_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
    return format;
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
    for (auto* s = reinterpret_cast<const VkBaseInStructure*>(createInfo.pNext); s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO &&
            reinterpret_cast<const VkImageFormatListCreateInfo*>(s)->viewFormatCount > 0) {
            desc.hasFormatList = true;
        }
        if (s->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO &&
            reinterpret_cast<const VkExternalMemoryImageCreateInfo*>(s)->handleTypes != 0) {
            desc.hasExternalMemory = true;
        }
    }
    return desc;
}

AstcBc3Decision decideAstcBc3(AstcBc3Mode mode, const AstcBc3ImageDesc& image,
                              const AstcBc3Options& options) {
    if (!isAstcLdr(image.format)) return {false, AstcBc3Reason::NotAstc};
    switch (mode) {
        case AstcBc3Mode::Off:
            return {false, AstcBc3Reason::ModeOff};
        case AstcBc3Mode::All:
            return {true, AstcBc3Reason::ModeAll};
        case AstcBc3Mode::ColorOnly:
            break;
    }
    if (mode != AstcBc3Mode::ColorOnly) return {false, AstcBc3Reason::ModeOff};

    // Each condition is a reason to keep RGBA8; the first one that applies is reported.
    //
    // UNORM: BC3 stores RGB as BC1, a line segment with 4 points per 4x4 block. Colour survives
    // that (offline: 35-42 dB, mean brightness within 0.6 %), data with independent channels
    // does not: terrain blend weights off by up to 0.9 at material borders, ids / layer indices
    // in 5-bit channels (only 32 of 256 values exact), packed masks, xyz normals (10 degrees
    // mean). With =1 the ground in Arknights: Endfield turned into grey streaks, rectangular
    // blocks and right-angled seams, some rock got another material. Both games use a linear
    // workflow: colour textures are SRGB, data textures UNORM (11-28 per-format logs). The
    // create info cannot tell UNORM colour from UNORM data, so all UNORM stays RGBA8.
    if (!isAstcLdrSrgb(image.format)) return {false, AstcBc3Reason::UnormFormat};
    //
    // 3D: the decompression writes the output image through createDefaultImageView(), which for
    // a 3D image is a VK_IMAGE_VIEW_TYPE_3D view of format R32G32B32A32_UINT on the BC3 image.
    // A non-compressed view of a BLOCK_TEXEL_VIEW_COMPATIBLE image must not be 3D
    // (VUID-VkImageViewCreateInfo-image-04739, from memory, not checked against the spec text),
    // so what lands in the image is not defined. With
    // =1, Honkai: Star Rail (which has ASTC 4x4 UNORM 3D images) got 20-40 % darker scenes and,
    // on 11-28, solid colour patches; a 32^3 LUT encoded correctly to BC3 only darkens by 1-2 %
    // (offline), so the content was wrong, not just lossy. 1D images cannot hold BC blocks.
    if (image.imageType != VK_IMAGE_TYPE_2D) return {false, AstcBc3Reason::NotImage2D};
    // Arrays and cube maps: the write view is a 2D_ARRAY view of all the layers. Such a
    // non-compressed view of a block-texel-view-compatible image needs layerCount == 1 unless
    // VK_KHR_maintenance6 is enabled and blockTexelViewCompatibleMultipleLayers is true
    // (VUID-VkImageViewCreateInfo-image-09487, from memory). The host does not enable
    // maintenance6. The RTX 4070 SUPER here reports the property, so this is about other
    // drivers, but it is not allowed. One write view per layer would lift this.
    if (image.arrayLayers != 1) return {false, AstcBc3Reason::MultiLayer};
    if (image.flags != 0) return {false, AstcBc3Reason::Flags};
    if (image.hasFormatList) return {false, AstcBc3Reason::FormatList};
    if (image.hasExternalMemory) return {false, AstcBc3Reason::ExternalMemory};
    constexpr VkImageUsageFlags kPlainUsage = VK_IMAGE_USAGE_SAMPLED_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (image.usage & ~kPlainUsage) return {false, AstcBc3Reason::Usage};
    if (image.tiling != VK_IMAGE_TILING_OPTIMAL) return {false, AstcBc3Reason::Tiling};
    if (image.samples != VK_SAMPLE_COUNT_1_BIT) return {false, AstcBc3Reason::Samples};
    // Edge blocks of sizes that are not multiples of 4: no longer a reason. The shader clamps its
    // reads to the level's size (astcBc3SourceTexel), so the pixels of an edge block past the
    // image repeat the last column / row and never read past the last ASTC block. In
    // Arknights: Endfield this was 925 SRGB images / 224 MB on 11-29. The old rule stays behind
    // ANDROID_EMU_VK_ASTC_BC3_EXCLUDE_EDGES=1.
    if (options.excludeEdgeBlocks &&
        !astcBc3BlocksInsideAstcGrid(image.extent, image.mipLevels,
                                     astcBlockExtent(image.format))) {
        return {false, AstcBc3Reason::EdgeBlocks};
    }
    return {true, AstcBc3Reason::Transcoded};
}

bool astcBc3PossibleForFormat(AstcBc3Mode mode, VkFormat format) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return false;
        case AstcBc3Mode::All:
            return isAstcLdr(format);
        case AstcBc3Mode::ColorOnly:
            return isAstcLdrSrgb(format);
    }
    return false;
}

const char* string_AstcBc3Mode(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return "0 (off)";
        case AstcBc3Mode::All:
            return "1 (every ASTC image, 0.43.0 behaviour)";
        case AstcBc3Mode::ColorOnly:
            return "2 (only SRGB colour textures that are safe as BC3, the rest RGBA8)";
    }
    return "unknown";
}

const char* string_AstcBc3Reason(AstcBc3Reason reason) {
    switch (reason) {
        case AstcBc3Reason::NotAstc:
            return "not ASTC, own decoder";
        case AstcBc3Reason::ModeOff:
            return "ASTC BC3 mode 0";
        case AstcBc3Reason::ModeAll:
            return "ANDROID_EMU_VK_ASTC_BC3=1 transcodes every ASTC image";
        case AstcBc3Reason::Transcoded:
            return "SRGB colour texture, 2D, one layer, plain sampled";
        case AstcBc3Reason::UnormFormat:
            return "UNORM, may hold data";
        case AstcBc3Reason::NotImage2D:
            return "1D or 3D image";
        case AstcBc3Reason::MultiLayer:
            return "more than one array layer";
        case AstcBc3Reason::Flags:
            return "has create flags";
        case AstcBc3Reason::FormatList:
            return "has a view format list";
        case AstcBc3Reason::ExternalMemory:
            return "uses external memory";
        case AstcBc3Reason::Usage:
            return "usage beyond sampled and transfer";
        case AstcBc3Reason::Tiling:
            return "not optimal tiling";
        case AstcBc3Reason::Samples:
            return "multisampled";
        case AstcBc3Reason::EdgeBlocks:
            return "edge BC3 blocks would read past the ASTC blocks, "
                   "ANDROID_EMU_VK_ASTC_BC3_EXCLUDE_EDGES=1";
    }
    return "unknown";
}

bool parseAstcBc3Mode(const std::string& value, AstcBc3Mode* mode) {
    if (value == "0") {
        *mode = AstcBc3Mode::Off;
        return true;
    }
    if (value == "1") {
        *mode = AstcBc3Mode::All;
        return true;
    }
    if (value == "2") {
        *mode = AstcBc3Mode::ColorOnly;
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
    if (vulkanSnapshots) return "VulkanSnapshots is on (snapshots cannot hold BC3 images)";
    return "";
}

AstcBc3Mode resolveAstcBc3Mode(const AstcBc3Setting& setting, bool gpuAstcEmulation,
                               bool vulkanSnapshots,
                               const std::function<std::string()>& hostMissing,
                               const std::function<bool()>& pipelineBuilds,
                               std::string* blocker, bool* hostRefused) {
    *blocker = astcBc3ConfigBlocker(setting.mode, gpuAstcEmulation, vulkanSnapshots);
    *hostRefused = false;
    if (setting.mode == AstcBc3Mode::Off) return AstcBc3Mode::Off;
    if (!blocker->empty()) return AstcBc3Mode::Off;
    const std::string missing = hostMissing ? hostMissing() : std::string("no host check");
    if (!missing.empty()) {
        *blocker = "this GPU lacks: " + missing;
    } else if (!pipelineBuilds || !pipelineBuilds()) {
        *blocker = "AstcToBc3 compute pipeline creation failed";
    } else {
        return setting.mode;
    }
    *hostRefused = true;
    return AstcBc3Mode::Off;
}

bool astcBc3ModeWarning(const AstcBc3Setting& setting, bool hostRefused) {
    return setting.source == AstcBc3ModeSource::EnvUnknown ||
           (setting.source == AstcBc3ModeSource::Env && setting.mode != AstcBc3Mode::Off &&
            hostRefused);
}

namespace {

// "2" for the mode's value in the line: string_AstcBc3Mode() starts with it.
const char* modeNumber(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return "0";
        case AstcBc3Mode::All:
            return "1";
        case AstcBc3Mode::ColorOnly:
            return "2";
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
                    " is not 0, 1 or 2 and is taken as 0";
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
    if (!caps.textureCompressionBC) add("textureCompressionBC");
    // BLIT_SRC: the guest is told ASTC can be blitted from (with BC3 possible, the reported
    // features are the intersection of the RGBA8 and the BC3 ones), and a blit reads the output
    // image. The spec makes all of these mandatory for BC formats when textureCompressionBC is
    // reported, so this only refuses drivers that break that.
    constexpr VkFormatFeatureFlags kBc3Features =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((caps.bc3SrgbFeatures & kBc3Features) != kBc3Features) {
        add("BC3_SRGB sampled, filtered, blitted from and copied");
    }
    if (!caps.bc3SrgbImage) add("BC3_SRGB storage + block texel view images");
    if (mode == AstcBc3Mode::All) {
        if ((caps.bc3UnormFeatures & kBc3Features) != kBc3Features) {
            add("BC3_UNORM sampled, filtered, blitted from and copied");
        }
        if (!caps.bc3UnormImage) add("BC3_UNORM storage + block texel view images");
    }
    if (!(caps.rgba32uiFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
        add("R32G32B32A32_UINT storage images");
    }
    return missing;
}

bool parseAstcBc3ExcludeEdges(const std::string& value, bool* exclude) {
    *exclude = value == "1";
    return value.empty() || value == "0" || value == "1";
}

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
