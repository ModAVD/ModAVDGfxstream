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
#pragma once

// MAS local (ModAVD/ModAVD#254): which emulated ASTC images the GPU decompression transcodes to
// BC3 or BC7 instead of decoding them to RGBA8 (ANDROID_EMU_VK_ASTC_BC3). The names say BC3 for the
// feature as a whole, because that is what it started with. The decision is made once per
// image, from what vkCreateImage gets, by decideAstcBc3(); CompressedImageInfo keeps the result and
// derives the output format, the shader and the dispatch from it. Pure functions, no Vulkan calls,
// so that they can be unit tested.

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gfxstream {
namespace host {
namespace vk {

// Values of ANDROID_EMU_VK_ASTC_BC3 (read once at startup, VkEmulation::initFeatures):
enum class AstcBc3Mode {
    // 0: keep the original RGBA8 path.
    Off = 0,
    // 2, opt-in: transcode only eligible ordinary 2D color textures.
    ColorOnly = 2,
    // 3, the default: transcode the same images to BC7, and also UNORM ones, and ones with views in
    // both.
    Bc7 = 3,
};

// The mode when ANDROID_EMU_VK_ASTC_BC3 is unset or empty.
// Off costs 4 bytes per texel. Games with many ASTC textures fill the memory of 6 and 8 GB GPUs
// that way and the emulator goes down with the device (ModAVD/ModAVD#921).
constexpr AstcBc3Mode kAstcBc3DefaultMode = AstcBc3Mode::Bc7;

// Where the requested mode came from; the startup line says it (problem reports go by it).
enum class AstcBc3ModeSource {
    Default,     // ANDROID_EMU_VK_ASTC_BC3 unset or empty: kAstcBc3DefaultMode
    Env,         // "0", "2" or "3"
    EnvUnknown,  // any other value: Off (the old behaviour), with a warning
};

struct AstcBc3Setting {
    AstcBc3Mode mode = AstcBc3Mode::Off;  // requested, before the configuration and host checks
    AstcBc3ModeSource source = AstcBc3ModeSource::Default;
    std::string value;  // the variable's value as read, for the log line
};

// ANDROID_EMU_VK_ASTC_BC3's value (empty when unset) -> the requested mode and its source.
AstcBc3Setting astcBc3SettingFromEnv(const std::string& value);

// Why `mode` cannot be used whatever the GPU offers, "" if it can (always "" for Off):
//   - the ASTC emulation does not run on the GPU (`gpuAstcEmulation` false). With CPU decoding
//     the RGBA8 the CPU decodes would be copied into the BC3 image; with no emulation there is
//     nothing to transcode.
//   - VulkanSnapshots is on (`vulkanSnapshots`): a snapshot saves the output image, and BC
//     formats have no snapshot transfer info, so BC images would come back undefined, and a
//     snapshot saved with another mode would be read out of step.
std::string astcBc3ConfigBlocker(AstcBc3Mode mode, bool gpuAstcEmulation, bool vulkanSnapshots);

// The mode VkEmulation::initFeatures sets: setting.mode, or Off if astcBc3ConfigBlocker() or
// the host says no. `hostMissing` is only called for modes 2 and 3 that the configuration allows
// (it queries the GPU and builds the pipeline) and returns what the host lacks, "" for nothing.
// `blocker` gets why setting.mode was not used ("" if it was), `hostRefused` whether the host
// was the reason (logged as a warning).
AstcBc3Mode resolveAstcBc3Mode(const AstcBc3Setting& setting, bool gpuAstcEmulation,
                               bool vulkanSnapshots,
                               const std::function<std::string()>& hostMissing,
                               std::string* blocker, bool* hostRefused);

// The one startup line that says which mode is used and where it came from, for example
//   MAS: GPU ASTC emulation, ASTC BC3 mode 0 (off), from ANDROID_EMU_VK_ASTC_BC3=0
// `used` is the mode after the checks; `blocker` is why setting.mode was not used ("" if it was).
std::string astcBc3ModeLine(const AstcBc3Setting& setting, AstcBc3Mode used,
                            const std::string& blocker);

// Why an image got the decoder it got. One value per image: the first condition that decided it.
enum class AstcBc3Reason {
    NotAstc,  // ETC2 / EAC (or anything else): their own shaders, never transcoded
    ModeOff,  // mode 0: =0, an unknown value, or the requested mode could not be used here
    // Modes 2 and 3: met every condition.
    Transcoded,
    TranscodedUnorm,  // mode 3 only
    // modes 2 and 3, kept RGBA8 because of:
    UnormFormat,  // mode 2: ASTC *_UNORM_BLOCK: may hold data (normals, masks, weights, indices)
    NotImage2D,   // 1D or 3D image
    MultiLayer,   // more than one array layer (cube maps too)
    Flags,        // create flags (CUBE_COMPATIBLE, sparse, ...), but see decideAstcBc3() for
                  // MUTABLE_FORMAT
    CreateChain,  // images with additional create requirements in pNext
    Usage,        // not sampled, or used for something other than sampling or transfers
    Tiling,       // not VK_IMAGE_TILING_OPTIMAL
    Samples,
    NoDispatchBase,  // the guest's VkDevice has no vkCmdDispatchBase (below Vulkan 1.1)
    TooLarge,         // mode 3: more than kAstcBc7MaxTexels
    HostImageLimits,      // more than one sample
};

// The parts of a VkImageCreateInfo the decision looks at.
struct AstcBc3ImageDesc {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageType imageType = VK_IMAGE_TYPE_2D;
    VkExtent3D extent = {1, 1, 1};
    uint32_t mipLevels = 1;
    uint32_t arrayLayers = 1;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageTiling tiling = VK_IMAGE_TILING_OPTIMAL;
    VkImageUsageFlags usage = 0;
    VkImageCreateFlags flags = 0;
    // Something in pNext other than a format list with only the UNORM and SRGB formats of the
    // image's block size.
    bool hasCreateChain = false;
};

AstcBc3ImageDesc astcBc3ImageDesc(const VkImageCreateInfo& createInfo);

// What an emulated ASTC image is stored as.
enum class AstcOutput { Rgba8, Bc3, Bc7 };

// What the images that `mode` transcodes are stored as, Rgba8 for Off.
AstcOutput astcBc3ModeOutput(AstcBc3Mode mode);

// Mode 3 keeps larger images as RGBA8. How long transcoding takes depends on the number of texels,
// whatever the shape, and BC7 takes about 3 times as long as RGBA8. Windows resets a GPU that
// doesn't respond for 2 s, which matters for slow ones.
constexpr uint64_t kAstcBc7MaxTexels = 8192 * 8192;

// The BC3 and BC7 shaders work through a mip level in tiles of at most this many texels in each
// direction, with one dispatch per tile. GPUs can switch to other work between two dispatches, but
// not all of them can do it within one. A multiple of the 8 texels of a work group.
constexpr uint32_t kAstcBcTileSize = 2048;

// Calls dispatch with the base work group (x, y) and the number of work groups (x, y) of every
// tile of a mip level of width x height texels.
template <class Dispatch>
void forEachAstcBcTile(uint32_t width, uint32_t height, Dispatch&& dispatch) {
    constexpr uint32_t kGroupSize = 8;
    constexpr uint32_t kTileGroups = kAstcBcTileSize / kGroupSize;
    static_assert(kAstcBcTileSize % kGroupSize == 0);
    const uint32_t groupsX = (width + kGroupSize - 1) / kGroupSize;
    const uint32_t groupsY = (height + kGroupSize - 1) / kGroupSize;
    for (uint32_t y = 0; y < groupsY; y += kTileGroups) {
        for (uint32_t x = 0; x < groupsX; x += kTileGroups) {
            dispatch(x, y, std::min(kTileGroups, groupsX - x), std::min(kTileGroups, groupsY - y));
        }
    }
}

struct AstcBc3Decision {
    AstcOutput output = AstcOutput::Rgba8;
    AstcBc3Reason reason = AstcBc3Reason::NotAstc;

    bool transcoded() const { return output != AstcOutput::Rgba8; }
};

// Modes 2 and 3 accept only optimal 2D, single-layer, single-sample, sampled images
// without cube, sparse or chained creation requirements, of the formats
// that astcBc3PossibleForFormat() allows. Transfer
// usages may be present. The shader clamps partial blocks to the mip dimensions.
// Mode 3 also accepts MUTABLE_FORMAT. ANGLE sets it on every ASTC texture, so that GLES games
// can switch between UNORM and SRGB views. These are the only LDR formats that are compatible
// with an ASTC format, and BC7 has both. Mode 2 cannot: a UNORM view has no BC3 format here.
// The bounded host check reuses startup properties, not another host query per image.
// `hasDispatchBase` is about the VkDevice of the image, which can have a lower version than ours.
AstcBc3Decision decideAstcBc3(AstcBc3Mode mode, const AstcBc3ImageDesc& image,
                              const VkImageFormatProperties* hostBc = nullptr,
                              bool hasDispatchBase = true);

// Whether some image of `format` can be transcoded in `mode`. Format queries have no
// image; an image of such a format can get BC3 / BC7 or RGBA8, so they have to report
// what both support.
//   - ColorOnly: the SRGB formats.
//   - Bc7: also the UNORM formats, whatever the block size. What BC7 loses hardly depends on it:
//     about 0.2 degrees on average for normal maps, from 4x4 to 6x6. A 5x5 image is about as close
//     to the original after BC7 as a 6x6 one is before it. RGBA8 takes 4 times the memory, and
//     games fill the GPU's with 5x5 UNORM atlases (ModAVD/ModAVD#1066).
bool astcBc3PossibleForFormat(AstcBc3Mode mode, VkFormat format);

// ASTC LDR formats (the ones the emulation handles).
bool isAstcLdrSrgb(VkFormat format);
bool isAstcLdrUnorm(VkFormat format);
inline bool isAstcLdr(VkFormat format) { return isAstcLdrSrgb(format) || isAstcLdrUnorm(format); }

// Block size of an ASTC LDR format, {0, 0} for anything else.
VkExtent2D astcBlockExtent(VkFormat format);

// The column (or row) the BC3 and BC7 shaders decode for position `pos` of a mip level `size`
// pixels wide (or high): their decodeRGBA() does texelPos = min(texelPos, mipSize - 1), so the edge
// blocks repeat the last column / row. `size` is at least 1. The C++ copy exists for the unit
// tests; keep the two the same.
inline uint32_t astcBc3SourceTexel(uint32_t pos, uint32_t size) {
    return pos < size ? pos : size - 1;
}

// The base Z work group for the dispatch of a mip level. The shaders need the exact size of the
// level, but only know the number of ASTC blocks. This is what is missing: how many texels of the
// last block are inside of the level, minus 1, in 4 bits each (a block has at most 12x12 texels).
inline uint32_t astcBc3BaseGroupZ(uint32_t width, uint32_t height, VkExtent2D block) {
    return (width - 1) % block.width | ((height - 1) % block.height) << 4;
}

// The formats that the images transcoded in `mode` are stored in.
std::vector<VkFormat> astcBc3OutputFormats(AstcBc3Mode mode);

// What the host GPU offers that a mode needs, gathered once at startup
// (VkEmulation::initFeatures) before ANDROID_EMU_VK_ASTC_BC3=2 or 3 takes effect.
struct AstcBc3HostCaps {
    uint32_t instanceApiVersion = 0;  // the instance the emulation created
    uint32_t deviceApiVersion = 0;    // VkPhysicalDeviceProperties::apiVersion
    // VkPhysicalDeviceSubgroupProperties (needs vkGetPhysicalDeviceProperties2 and Vulkan 1.1)
    bool subgroupPropertiesKnown = false;
    uint32_t subgroupSize = 0;
    VkShaderStageFlags subgroupStages = 0;
    VkSubgroupFeatureFlags subgroupOperations = 0;
    // VkPhysicalDeviceSubgroupSizeControlProperties::minSubgroupSize, 0 if not known (no
    // VK_EXT_subgroup_size_control and not Vulkan 1.3). Not known is refused.
    uint32_t minSubgroupSize = 0;
    uint32_t maxSubgroupSize = 0;       // the same
    bool textureCompressionBC = false;  // VkPhysicalDeviceFeatures, as reported
    // optimalTilingFeatures that all of astcBc3OutputFormats() have, and the ones of
    // R32G32B32A32_UINT (the write view)
    VkFormatFeatureFlags bcFeatures = 0;
    VkFormatFeatureFlags rgba32uiFeatures = 0;
    // vkGetPhysicalDeviceImageFormatProperties() succeeds, for all of astcBc3OutputFormats(), for
    // the output image as CompressedImageInfo creates it: 2D, optimal, SAMPLED | TRANSFER_SRC |
    // TRANSFER_DST | STORAGE, MUTABLE_FORMAT | EXTENDED_USAGE | BLOCK_TEXEL_VIEW_COMPATIBLE.
    bool bcImage = false;
    VkImageFormatProperties bcImageProperties = {};  // the smallest limits of these formats
};

// Empty if `mode` can run on this host, otherwise what is missing ("; "
// separated, for the log line). What the two shaders need: SPIR-V 1.3 (Vulkan 1.1), the
// GroupNonUniform, GroupNonUniformShuffle and GroupNonUniformClustered capabilities in compute
// shaders, and subgroups of at least 16 lanes, always (clusters of 16 lanes are one 4x4 block;
// a driver that may run compute shaders with fewer lanes, minSubgroupSize < 16, is refused too,
// and so is one that does not say its minimum: no Vulkan 1.3 and no
// VK_EXT_subgroup_size_control, old drivers). Bc7 also refuses subgroups of more than 64 lanes,
// which a workgroup of 64 cannot fill. What the output image needs: BC3 or BC7 sampled with linear
// filtering, blitted from (the guest blits from the image itself, which is the BC one) and copied,
// BC images that can be created STORAGE + EXTENDED_USAGE + BLOCK_TEXEL_VIEW_COMPATIBLE, and
// R32G32B32A32_UINT storage images. Off needs nothing.
std::string astcBc3MissingHostSupport(AstcBc3Mode mode, const AstcBc3HostCaps& caps);

// The format an emulated ASTC image (or a view of `format` on it) is stored in: BC3_SRGB, BC7_SRGB
// or R8G8B8A8_SRGB for a color texture, BC7_UNORM or R8G8B8A8_UNORM for a UNORM texture (never
// BC3). Other formats are unchanged.
VkFormat astcOutputFormat(VkFormat format, AstcOutput output);

// The BC format that `mode` uses, for log lines: "BC3_SRGB" or "BC7".
const char* astcBc3FormatName(AstcBc3Mode mode);
const char* string_AstcBc3Mode(AstcBc3Mode mode);
const char* string_AstcBc3Reason(AstcBc3Reason reason);

// Parses an explicit ANDROID_EMU_VK_ASTC_BC3 value: "0" gives Off, "2" ColorOnly, "3" Bc7.
// Returns false (and sets Off) for anything else, the empty string too: unset is not a value,
// astcBc3SettingFromEnv() turns it into kAstcBc3DefaultMode.
bool parseAstcBc3Mode(const std::string& value, AstcBc3Mode* mode);

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
