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
    }
    return desc;
}

AstcBc3Decision decideAstcBc3(AstcBc3Mode mode, const AstcBc3ImageDesc& image) {
    if (!isAstcLdr(image.format)) return {false, AstcBc3Reason::NotAstc};
    switch (mode) {
        case AstcBc3Mode::Off:
            return {false, AstcBc3Reason::ModeOff};
        case AstcBc3Mode::All:
            return {true, AstcBc3Reason::ModeAll};
    }
    return {false, AstcBc3Reason::ModeOff};
}

const char* string_AstcBc3Mode(AstcBc3Mode mode) {
    switch (mode) {
        case AstcBc3Mode::Off:
            return "0 (off)";
        case AstcBc3Mode::All:
            return "1 (every ASTC image, 0.43.0 behaviour)";
    }
    return "unknown";
}

const char* string_AstcBc3Reason(AstcBc3Reason reason) {
    switch (reason) {
        case AstcBc3Reason::NotAstc:
            return "not ASTC, own decoder";
        case AstcBc3Reason::ModeOff:
            return "ANDROID_EMU_VK_ASTC_BC3 off";
        case AstcBc3Reason::ModeAll:
            return "ANDROID_EMU_VK_ASTC_BC3=1 transcodes every ASTC image";
    }
    return "unknown";
}

bool parseAstcBc3Mode(const std::string& value, AstcBc3Mode* mode) {
    if (value.empty() || value == "0") {
        *mode = AstcBc3Mode::Off;
        return true;
    }
    if (value == "1") {
        *mode = AstcBc3Mode::All;
        return true;
    }
    *mode = AstcBc3Mode::Off;
    return false;
}

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
