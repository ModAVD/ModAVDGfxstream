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
// BC3 instead of decoding them to RGBA8 (ANDROID_EMU_VK_ASTC_BC3). The decision is made once per
// image, from what vkCreateImage gets, by decideAstcBc3(); CompressedImageInfo keeps the result and
// derives the output format, the shader and the dispatch from it. Pure functions, no Vulkan calls,
// so that they can be unit tested.

#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <string>

namespace gfxstream {
namespace host {
namespace vk {

// Values of ANDROID_EMU_VK_ASTC_BC3 (read once at startup, VkEmulation::initFeatures):
enum class AstcBc3Mode {
    // 0: every emulated ASTC image is decoded to RGBA8, the behaviour before ColorOnly became the
    // default. Also what an unknown value gives, and what any mode falls back to when the host
    // or the configuration cannot run it (astcBc3ConfigBlocker, astcBc3MissingHostSupport).
    Off,
    // 1: every emulated ASTC image is transcoded to BC3, whatever its format, type or layer
    // count. This is the behaviour of 0.43.0, kept unchanged for comparison; it is known to give
    // wrong pictures (ModAVD/ModAVD#254).
    All,
    // 2, and the default (unset or empty): only images that are safe to store as BC3 are
    // transcoded, every other ASTC image is decoded to RGBA8 as with Off. See decideAstcBc3() for
    // the conditions.
    ColorOnly,
};

// The mode when ANDROID_EMU_VK_ASTC_BC3 is unset or empty.
constexpr AstcBc3Mode kAstcBc3DefaultMode = AstcBc3Mode::ColorOnly;

// Where the requested mode came from; the startup line says it (problem reports go by it).
enum class AstcBc3ModeSource {
    Default,     // ANDROID_EMU_VK_ASTC_BC3 unset or empty: kAstcBc3DefaultMode
    Env,         // "0", "1" or "2"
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
//     formats have no snapshot transfer info, so BC3 images would come back undefined, and a
//     snapshot saved with another mode would be read out of step.
std::string astcBc3ConfigBlocker(AstcBc3Mode mode, bool gpuAstcEmulation, bool vulkanSnapshots);

// The mode VkEmulation::initFeatures sets: setting.mode, or Off if astcBc3ConfigBlocker() or
// the host says no. Query the GPU only for modes 1 / 2 that the configuration allows, then
// build a test pipeline only if the GPU reports all required features. `blocker` gets why
// setting.mode was not used ("" if it was), `hostRefused` whether the host was the reason.
AstcBc3Mode resolveAstcBc3Mode(const AstcBc3Setting& setting, bool gpuAstcEmulation,
                               bool vulkanSnapshots,
                               const std::function<std::string()>& hostMissing,
                               const std::function<bool()>& pipelineBuilds,
                               std::string* blocker, bool* hostRefused);

// The default falls back to RGBA8 on unsupported GPUs as part of normal startup.
bool astcBc3ModeWarning(const AstcBc3Setting& setting, bool hostRefused);

// The one startup line that says which mode is used and where it came from, for example
//   MAS: GPU ASTC emulation, ASTC BC3 mode 2 (...), from the default (ANDROID_EMU_VK_ASTC_BC3
//   unset)
// `used` is the mode after the checks; `blocker` is why setting.mode was not used ("" if it was).
std::string astcBc3ModeLine(const AstcBc3Setting& setting, AstcBc3Mode used,
                            const std::string& blocker);

// Why an image got the decoder it got. One value per image: the first condition that decided it.
enum class AstcBc3Reason {
    NotAstc,  // ETC2 / EAC (or anything else): their own shaders, never transcoded to BC3
    ModeOff,  // mode 0: =0, an unknown value, or the requested mode could not be used here
    ModeAll,  // ANDROID_EMU_VK_ASTC_BC3=1: every ASTC image
    // mode 2 (=2 or the default), transcoded: met every condition.
    Transcoded,
    // mode 2, kept RGBA8 because of:
    UnormFormat,  // ASTC *_UNORM_BLOCK: may hold data (normals, masks, weights, indices)
    NotImage2D,   // 1D or 3D image
    MultiLayer,   // more than one array layer (cube maps too)
    Flags,        // create flags other than none (MUTABLE_FORMAT, CUBE_COMPATIBLE, sparse, ...)
    FormatList,   // a VkImageFormatListCreateInfo in pNext
    ExternalMemory,  // external memory requires a compatible backing format
    Usage,        // usage other than SAMPLED / TRANSFER_SRC / TRANSFER_DST
    Tiling,       // not VK_IMAGE_TILING_OPTIMAL
    Samples,      // more than one sample
    // a mip level's last BC3 block would read past the last ASTC block without the shader's
    // clamp; only with AstcBc3Options::excludeEdgeBlocks (the shader clamps its reads now)
    EdgeBlocks,
};

// Read once at startup next to the mode.
struct AstcBc3Options {
    // ANDROID_EMU_VK_ASTC_BC3_EXCLUDE_EDGES=1: keep images whose edge BC3 blocks reach past the
    // last ASTC block (see astcBc3BlocksInsideAstcGrid) in RGBA8, as =2 did before the shader
    // clamped its reads to the level's size. A way back if the clamped edges look wrong.
    bool excludeEdgeBlocks = false;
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
    // A VkImageFormatListCreateInfo with at least one format is chained in pNext.
    bool hasFormatList = false;
    bool hasExternalMemory = false;
};

AstcBc3ImageDesc astcBc3ImageDesc(const VkImageCreateInfo& createInfo);

struct AstcBc3Decision {
    bool bc3 = false;
    AstcBc3Reason reason = AstcBc3Reason::NotAstc;
};

// With ColorOnly an ASTC image is transcoded only if its format is an ASTC *_SRGB_BLOCK one (the
// game says it holds colour; UNORM images can hold data that BC3's colour half destroys), it is
// a 2D image (the shader writes the BC3
// image through an R32G32B32A32_UINT view, and a non-compressed view of a block-texel-view-
// compatible image cannot be 3D; 1D cannot hold 4x4 blocks) with one array layer (such a view
// must have one layer unless maintenance6 is enabled, which the host does not do), and a plain
// sampled texture: no create
// flags, external memory or format list (so no views of another format, no cube / array / sparse use),
// VK_IMAGE_TILING_OPTIMAL, one sample, usage only SAMPLED / TRANSFER_SRC / TRANSFER_DST (no
// attachment or storage use, which BC3 cannot have). Sizes that are not multiples of 4 are fine:
// the shader clamps its reads to the level (astcBc3SourceTexel); only with
// options.excludeEdgeBlocks must every mip level also pass astcBc3BlocksInsideAstcGrid().
// Whatever is not known to be safe stays RGBA8, which only costs memory.
AstcBc3Decision decideAstcBc3(AstcBc3Mode mode, const AstcBc3ImageDesc& image,
                              const AstcBc3Options& options = {});

// Whether some image of `format` can be transcoded to BC3 in `mode`. Format queries have no
// image; with ColorOnly an image of such a format can get BC3 or RGBA8, so they have to report
// what both support.
bool astcBc3PossibleForFormat(AstcBc3Mode mode, VkFormat format);

// ASTC LDR formats (the ones the emulation handles).
bool isAstcLdrSrgb(VkFormat format);
bool isAstcLdrUnorm(VkFormat format);
inline bool isAstcLdr(VkFormat format) { return isAstcLdrSrgb(format) || isAstcLdrUnorm(format); }

// Block size of an ASTC LDR format, {0, 0} for anything else.
VkExtent2D astcBlockExtent(VkFormat format);

// The BC3 shader decodes all 16 pixels of every 4x4 block, also the ones past the edge of the
// image, and uses them to pick the block's endpoints. Without a clamp a pixel past the last ASTC
// block reads outside the image that holds the ASTC blocks (zeros with robustness: an all-zero
// ASTC block decodes to the magenta error colour), which pulls the endpoints of the whole edge
// block off. True if this cannot happen at any of the mip levels even without the clamp: for
// each level, roundUp(width, 4) <= roundUp(width, blockWidth), and the same for the height.
// Always true for power-of-two sizes and for 4x4, 8x8 and 12x12 blocks. Only used with
// AstcBc3Options::excludeEdgeBlocks now.
bool astcBc3BlocksInsideAstcGrid(VkExtent3D extent, uint32_t mipLevels, VkExtent2D astcBlock);

// The column (or row) the BC3 shader decodes for position `pos` of a mip level `size` pixels
// wide (or high): astc_to_bc3.comp's decodeRGBA() does texelPos = min(texelPos, mipSize - 1),
// so the edge blocks repeat the last column / row. `size` is at least 1. The C++ copy exists for
// the unit tests; keep the two the same.
inline uint32_t astcBc3SourceTexel(uint32_t pos, uint32_t size) {
    return pos < size ? pos : size - 1;
}

// What the host GPU offers that the BC3 path needs, gathered once at startup
// (VkEmulation::initFeatures) before ANDROID_EMU_VK_ASTC_BC3=1 / =2 takes effect.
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
    bool textureCompressionBC = false;  // VkPhysicalDeviceFeatures, as reported
    // optimalTilingFeatures of BC3_UNORM / BC3_SRGB and of R32G32B32A32_UINT (the write view)
    VkFormatFeatureFlags bc3UnormFeatures = 0;
    VkFormatFeatureFlags bc3SrgbFeatures = 0;
    VkFormatFeatureFlags rgba32uiFeatures = 0;
    // vkGetPhysicalDeviceImageFormatProperties() succeeds for the output image as
    // CompressedImageInfo creates it: 2D, optimal, SAMPLED | TRANSFER_SRC | TRANSFER_DST |
    // STORAGE, MUTABLE_FORMAT | EXTENDED_USAGE | BLOCK_TEXEL_VIEW_COMPATIBLE.
    bool bc3UnormImage = false;
    bool bc3SrgbImage = false;
};

// Empty if the BC3 path can run on this host in `mode`, otherwise what is missing ("; "
// separated, for the log line). What astc_to_bc3.comp needs: SPIR-V 1.3 (Vulkan 1.1), the
// GroupNonUniform, GroupNonUniformShuffle and GroupNonUniformClustered capabilities in compute
// shaders, and subgroups of at least 16 lanes, always (clusters of 16 lanes are one 4x4 block;
// a driver that may run compute shaders with fewer lanes, minSubgroupSize < 16, is refused too,
// and so is one that does not say its minimum: no Vulkan 1.3 and no
// VK_EXT_subgroup_size_control, old drivers). What the output image needs: BC3 sampled with
// linear filtering, blitted from (the guest blits from the image itself, which is the BC3 one)
// and copied, BC3 images that can be created STORAGE + EXTENDED_USAGE +
// BLOCK_TEXEL_VIEW_COMPATIBLE, and R32G32B32A32_UINT storage images. =2 only uses BC3_SRGB, =1
// both BC3 formats; Off needs nothing.
std::string astcBc3MissingHostSupport(AstcBc3Mode mode, const AstcBc3HostCaps& caps);

// Parses ANDROID_EMU_VK_ASTC_BC3_EXCLUDE_EDGES: empty and "0" give false, "1" true. Returns false
// (and sets false) for a value it does not know.
bool parseAstcBc3ExcludeEdges(const std::string& value, bool* exclude);

// The format an emulated ASTC image (or a view of `format` on it) is stored in: BC3_SRGB /
// BC3_UNORM when transcoded, R8G8B8A8_SRGB / R8G8B8A8_UNORM when decoded; the sRGB-ness always
// follows `format`. Returns `format` unchanged if it is not an ASTC LDR format.
VkFormat astcOutputFormat(VkFormat format, bool bc3);

const char* string_AstcBc3Mode(AstcBc3Mode mode);
const char* string_AstcBc3Reason(AstcBc3Reason reason);

// Parses an explicit ANDROID_EMU_VK_ASTC_BC3 value: "0" gives Off, "1" All, "2" ColorOnly.
// Returns false (and sets Off) for anything else, the empty string too: unset is not a value,
// astcBc3SettingFromEnv() turns it into kAstcBc3DefaultMode.
bool parseAstcBc3Mode(const std::string& value, AstcBc3Mode* mode);

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
