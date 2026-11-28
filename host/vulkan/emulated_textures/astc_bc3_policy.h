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
#include <string>

namespace gfxstream {
namespace host {
namespace vk {

// Values of ANDROID_EMU_VK_ASTC_BC3 (read once at startup):
enum class AstcBc3Mode {
    // Unset or 0: every emulated ASTC image is decoded to RGBA8.
    Off,
    // 1: every emulated ASTC image is transcoded to BC3, whatever its format, type or layer
    // count. This is the behaviour of 0.43.0, kept unchanged for comparison; it is known to give
    // wrong pictures (ModAVD/ModAVD#254).
    All,
};

// Why an image got the decoder it got. One value per image: the first condition that decided it.
enum class AstcBc3Reason {
    NotAstc,  // ETC2 / EAC (or anything else): their own shaders, never transcoded to BC3
    ModeOff,  // ANDROID_EMU_VK_ASTC_BC3 unset or 0
    ModeAll,  // ANDROID_EMU_VK_ASTC_BC3=1: every ASTC image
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
};

AstcBc3ImageDesc astcBc3ImageDesc(const VkImageCreateInfo& createInfo);

struct AstcBc3Decision {
    bool bc3 = false;
    AstcBc3Reason reason = AstcBc3Reason::NotAstc;
};

AstcBc3Decision decideAstcBc3(AstcBc3Mode mode, const AstcBc3ImageDesc& image);

// ASTC LDR formats (the ones the emulation handles).
bool isAstcLdrSrgb(VkFormat format);
bool isAstcLdrUnorm(VkFormat format);
inline bool isAstcLdr(VkFormat format) { return isAstcLdrSrgb(format) || isAstcLdrUnorm(format); }

// Block size of an ASTC LDR format, {0, 0} for anything else.
VkExtent2D astcBlockExtent(VkFormat format);

// The format an emulated ASTC image (or a view of `format` on it) is stored in: BC3_SRGB /
// BC3_UNORM when transcoded, R8G8B8A8_SRGB / R8G8B8A8_UNORM when decoded; the sRGB-ness always
// follows `format`. Returns `format` unchanged if it is not an ASTC LDR format.
VkFormat astcOutputFormat(VkFormat format, bool bc3);

const char* string_AstcBc3Mode(AstcBc3Mode mode);
const char* string_AstcBc3Reason(AstcBc3Reason reason);

// Parses ANDROID_EMU_VK_ASTC_BC3. Empty and "0" give Off. Returns false (and sets Off) for a
// value it does not know.
bool parseAstcBc3Mode(const std::string& value, AstcBc3Mode* mode);

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
