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

// MAS local (ModAVD/ModAVD#254): tests for the per-image ASTC -> BC3 decision.

#include "emulated_textures/astc_bc3_policy.h"

#include <gtest/gtest.h>

#include <vector>

namespace gfxstream {
namespace host {
namespace vk {
namespace {

struct AstcFormat {
    VkFormat unorm;
    VkFormat srgb;
    uint32_t w, h;
};

const std::vector<AstcFormat>& allAstcFormats() {
    static const std::vector<AstcFormat> formats = {
        {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_FORMAT_ASTC_4x4_SRGB_BLOCK, 4, 4},
        {VK_FORMAT_ASTC_5x4_UNORM_BLOCK, VK_FORMAT_ASTC_5x4_SRGB_BLOCK, 5, 4},
        {VK_FORMAT_ASTC_5x5_UNORM_BLOCK, VK_FORMAT_ASTC_5x5_SRGB_BLOCK, 5, 5},
        {VK_FORMAT_ASTC_6x5_UNORM_BLOCK, VK_FORMAT_ASTC_6x5_SRGB_BLOCK, 6, 5},
        {VK_FORMAT_ASTC_6x6_UNORM_BLOCK, VK_FORMAT_ASTC_6x6_SRGB_BLOCK, 6, 6},
        {VK_FORMAT_ASTC_8x5_UNORM_BLOCK, VK_FORMAT_ASTC_8x5_SRGB_BLOCK, 8, 5},
        {VK_FORMAT_ASTC_8x6_UNORM_BLOCK, VK_FORMAT_ASTC_8x6_SRGB_BLOCK, 8, 6},
        {VK_FORMAT_ASTC_8x8_UNORM_BLOCK, VK_FORMAT_ASTC_8x8_SRGB_BLOCK, 8, 8},
        {VK_FORMAT_ASTC_10x5_UNORM_BLOCK, VK_FORMAT_ASTC_10x5_SRGB_BLOCK, 10, 5},
        {VK_FORMAT_ASTC_10x6_UNORM_BLOCK, VK_FORMAT_ASTC_10x6_SRGB_BLOCK, 10, 6},
        {VK_FORMAT_ASTC_10x8_UNORM_BLOCK, VK_FORMAT_ASTC_10x8_SRGB_BLOCK, 10, 8},
        {VK_FORMAT_ASTC_10x10_UNORM_BLOCK, VK_FORMAT_ASTC_10x10_SRGB_BLOCK, 10, 10},
        {VK_FORMAT_ASTC_12x10_UNORM_BLOCK, VK_FORMAT_ASTC_12x10_SRGB_BLOCK, 12, 10},
        {VK_FORMAT_ASTC_12x12_UNORM_BLOCK, VK_FORMAT_ASTC_12x12_SRGB_BLOCK, 12, 12},
    };
    return formats;
}

// ETC2 / EAC: emulated too, but with their own shaders. ANDROID_EMU_VK_ASTC_BC3 must never touch
// them (11-29 results.md item 5 read the pipeline log as if it did).
const std::vector<VkFormat>& etc2EacFormats() {
    static const std::vector<VkFormat> formats = {
        VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK,   VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK,
        VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK,
        VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK,
        VK_FORMAT_EAC_R11_UNORM_BLOCK,       VK_FORMAT_EAC_R11_SNORM_BLOCK,
        VK_FORMAT_EAC_R11G11_UNORM_BLOCK,    VK_FORMAT_EAC_R11G11_SNORM_BLOCK,
    };
    return formats;
}

// A plain colour texture as a game uploads it: 2D, one layer, full mip chain, sampled and
// written by copies.
AstcBc3ImageDesc colourTexture(VkFormat format, uint32_t w = 1024, uint32_t h = 1024) {
    AstcBc3ImageDesc d;
    d.format = format;
    d.imageType = VK_IMAGE_TYPE_2D;
    d.extent = {w, h, 1};
    d.mipLevels = 1;
    for (uint32_t m = (w > h ? w : h); m > 1; m >>= 1) ++d.mipLevels;
    d.arrayLayers = 1;
    d.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return d;
}

TEST(AstcBc3Policy, FormatTables) {
    for (const auto& f : allAstcFormats()) {
        EXPECT_TRUE(isAstcLdrUnorm(f.unorm)) << f.unorm;
        EXPECT_FALSE(isAstcLdrSrgb(f.unorm)) << f.unorm;
        EXPECT_TRUE(isAstcLdrSrgb(f.srgb)) << f.srgb;
        EXPECT_FALSE(isAstcLdrUnorm(f.srgb)) << f.srgb;
        EXPECT_EQ(astcBlockExtent(f.unorm).width, f.w);
        EXPECT_EQ(astcBlockExtent(f.unorm).height, f.h);
        EXPECT_EQ(astcBlockExtent(f.srgb).width, f.w);
        EXPECT_EQ(astcBlockExtent(f.srgb).height, f.h);
    }
    for (VkFormat f : etc2EacFormats()) {
        EXPECT_FALSE(isAstcLdr(f)) << f;
        EXPECT_EQ(astcBlockExtent(f).width, 0u);
    }
    EXPECT_FALSE(isAstcLdr(VK_FORMAT_BC3_SRGB_BLOCK));
    EXPECT_FALSE(isAstcLdr(VK_FORMAT_R8G8B8A8_SRGB));
}

// The sRGB-ness of the output always follows the ASTC format: SRGB -> BC3_SRGB / RGBA8_SRGB,
// UNORM -> BC3_UNORM / RGBA8_UNORM. A view of the other variant on the same image maps the same
// way (the output image is created MUTABLE_FORMAT).
TEST(AstcBc3Policy, OutputFormatKeepsSrgb) {
    for (const auto& f : allAstcFormats()) {
        EXPECT_EQ(astcOutputFormat(f.unorm, false), VK_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(astcOutputFormat(f.unorm, true), VK_FORMAT_BC3_UNORM_BLOCK);
        EXPECT_EQ(astcOutputFormat(f.srgb, false), VK_FORMAT_R8G8B8A8_SRGB);
        EXPECT_EQ(astcOutputFormat(f.srgb, true), VK_FORMAT_BC3_SRGB_BLOCK);
    }
    for (VkFormat f : etc2EacFormats()) {
        EXPECT_EQ(astcOutputFormat(f, true), f);
        EXPECT_EQ(astcOutputFormat(f, false), f);
    }
}

TEST(AstcBc3Policy, ParseMode) {
    AstcBc3Mode mode = AstcBc3Mode::All;
    EXPECT_TRUE(parseAstcBc3Mode("", &mode));
    EXPECT_EQ(mode, AstcBc3Mode::Off);
    EXPECT_TRUE(parseAstcBc3Mode("0", &mode));
    EXPECT_EQ(mode, AstcBc3Mode::Off);
    EXPECT_TRUE(parseAstcBc3Mode("1", &mode));
    EXPECT_EQ(mode, AstcBc3Mode::All);
    for (const char* bad : {"all", "srgb", "yes", "-1", "1 ", "9"}) {
        mode = AstcBc3Mode::All;
        EXPECT_FALSE(parseAstcBc3Mode(bad, &mode)) << bad;
        EXPECT_EQ(mode, AstcBc3Mode::Off) << bad;
    }
}

TEST(AstcBc3Policy, OffDecodesEverythingToRgba8) {
    for (const auto& f : allAstcFormats()) {
        for (VkFormat format : {f.unorm, f.srgb}) {
            const auto d = decideAstcBc3(AstcBc3Mode::Off, colourTexture(format));
            EXPECT_FALSE(d.bc3);
            EXPECT_EQ(d.reason, AstcBc3Reason::ModeOff);
        }
    }
}

// =1 must stay what 0.43.0 did: every ASTC image, also UNORM, 3D, 1D, arrays and attachments.
TEST(AstcBc3Policy, ModeAllIsTheOldBehaviour) {
    for (const auto& f : allAstcFormats()) {
        for (VkFormat format : {f.unorm, f.srgb}) {
            auto image = colourTexture(format, 30, 17);
            image.arrayLayers = 6;
            image.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
            image.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            for (VkImageType type : {VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D}) {
                image.imageType = type;
                const auto d = decideAstcBc3(AstcBc3Mode::All, image);
                EXPECT_TRUE(d.bc3) << format << " " << type;
                EXPECT_EQ(d.reason, AstcBc3Reason::ModeAll);
            }
        }
    }
}

TEST(AstcBc3Policy, Etc2AndEacAreNeverTranscoded) {
    for (AstcBc3Mode mode : {AstcBc3Mode::Off, AstcBc3Mode::All}) {
        for (VkFormat f : etc2EacFormats()) {
            const auto d = decideAstcBc3(mode, colourTexture(f));
            EXPECT_FALSE(d.bc3) << f;
            EXPECT_EQ(d.reason, AstcBc3Reason::NotAstc) << f;
        }
    }
}

TEST(AstcBc3Policy, ImageDescFromCreateInfo) {
    const VkFormat viewFormats[] = {VK_FORMAT_ASTC_4x4_SRGB_BLOCK, VK_FORMAT_ASTC_4x4_UNORM_BLOCK};
    VkImageFormatListCreateInfo list = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, nullptr, 2,
                                        viewFormats};
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    ci.extent = {256, 128, 1};
    ci.mipLevels = 9;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    auto d = astcBc3ImageDesc(ci);
    EXPECT_FALSE(d.hasFormatList);
    EXPECT_EQ(d.format, ci.format);
    EXPECT_EQ(d.extent.width, 256u);
    EXPECT_EQ(d.mipLevels, 9u);
    EXPECT_EQ(d.flags, ci.flags);
    ci.pNext = &list;
    EXPECT_TRUE(astcBc3ImageDesc(ci).hasFormatList);
    list.viewFormatCount = 0;
    EXPECT_FALSE(astcBc3ImageDesc(ci).hasFormatList);
}

}  // namespace
}  // namespace vk
}  // namespace host
}  // namespace gfxstream
