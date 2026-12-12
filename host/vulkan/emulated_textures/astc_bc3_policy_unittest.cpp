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

#include <gtest/gtest.h>

#include "emulated_textures/astc_bc3_policy.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "emulated_textures/astc_bc3_stats.h"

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
        EXPECT_TRUE(isAstcLdrUnorm(f.unorm)) << f
        .unorm;
        EXPECT_FALSE(isAstcLdrSrgb(f.unorm)) << f
        .unorm;
        EXPECT_TRUE(isAstcLdrSrgb(f.srgb)) << f
        .srgb;
        EXPECT_FALSE(isAstcLdrUnorm(f.srgb)) << f
        .srgb;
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
    EXPECT_TRUE(parseAstcBc3Mode("0", &mode));
    EXPECT_EQ(mode, AstcBc3Mode::Off);
    EXPECT_TRUE(parseAstcBc3Mode("1", &mode));
    EXPECT_EQ(mode, AstcBc3Mode::All);
    EXPECT_TRUE(parseAstcBc3Mode("2", &mode));
    EXPECT_EQ(mode, AstcBc3Mode::ColorOnly);
    // Unset is not a value: astcBc3SettingFromEnv() turns it into the default.
    for (const char* bad : {"", "all", "srgb", "yes", "off", "-1", "1 ", " 2", "9", "02", "3"}) {
        mode = AstcBc3Mode::All;
        EXPECT_FALSE(parseAstcBc3Mode(bad, &mode)) << bad;
        EXPECT_EQ(mode, AstcBc3Mode::Off) << bad;
    }
}

// Unset (or empty) is the safe tier, mode 2; =0 is the way back to RGBA8 for everything.
TEST(AstcBc3Policy, SettingFromEnv) {
    EXPECT_EQ(kAstcBc3DefaultMode, AstcBc3Mode::ColorOnly);
    auto s = astcBc3SettingFromEnv("");
    EXPECT_EQ(s.mode, AstcBc3Mode::ColorOnly);
    EXPECT_EQ(s.source, AstcBc3ModeSource::Default);
    s = astcBc3SettingFromEnv("0");
    EXPECT_EQ(s.mode, AstcBc3Mode::Off);
    EXPECT_EQ(s.source, AstcBc3ModeSource::Env);
    s = astcBc3SettingFromEnv("1");
    EXPECT_EQ(s.mode, AstcBc3Mode::All);
    EXPECT_EQ(s.source, AstcBc3ModeSource::Env);
    s = astcBc3SettingFromEnv("2");
    EXPECT_EQ(s.mode, AstcBc3Mode::ColorOnly);
    EXPECT_EQ(s.source, AstcBc3ModeSource::Env);
    // Unknown values are not the default: they are the old behaviour.
    for (const char* bad : {"all", "on", "off", "true", "-1", "1 ", " 2", "02", "3"}) {
        s = astcBc3SettingFromEnv(bad);
        EXPECT_EQ(s.mode, AstcBc3Mode::Off) << bad;
        EXPECT_EQ(s.source, AstcBc3ModeSource::EnvUnknown) << bad;
        EXPECT_EQ(s.value, bad);
    }
}

// The default decides every image exactly as =2 does.
TEST(AstcBc3Policy, DefaultDecidesLikeColorOnly) {
    const AstcBc3Mode def = astcBc3SettingFromEnv("").mode;
    for (const auto& f : allAstcFormats()) {
        for (VkFormat format : {f.unorm, f.srgb}) {
            std::vector<AstcBc3ImageDesc> images;
            images.push_back(colourTexture(format));
            auto d = colourTexture(format);
            d.extent = {70, 70, 1};
            d.mipLevels = 7;
            images.push_back(d);
            d = colourTexture(format);
            d.arrayLayers = 6;
            d.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
            images.push_back(d);
            d = colourTexture(format);
            d.imageType = VK_IMAGE_TYPE_3D;
            images.push_back(d);
            d = colourTexture(format);
            d.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            images.push_back(d);
            for (const auto& image : images) {
                for (bool edges : {false, true}) {
                    AstcBc3Options options;
                    options.excludeEdgeBlocks = edges;
                    const auto a = decideAstcBc3(def, image, options);
                    const auto b = decideAstcBc3(AstcBc3Mode::ColorOnly, image, options);
                    EXPECT_EQ(a.bc3, b.bc3) << format;
                    EXPECT_EQ(a.reason, b.reason) << format;
                }
            }
        }
        EXPECT_EQ(astcBc3PossibleForFormat(def, f.srgb),
                  astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f.srgb));
        EXPECT_EQ(astcBc3PossibleForFormat(def, f.unorm),
                  astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f.unorm));
    }
}

TEST(AstcBc3Policy, ConfigBlocker) {
    // Off is never blocked, whatever the configuration.
    EXPECT_EQ(astcBc3ConfigBlocker(AstcBc3Mode::Off, false, true), "");
    for (AstcBc3Mode mode : {AstcBc3Mode::All, AstcBc3Mode::ColorOnly}) {
        EXPECT_EQ(astcBc3ConfigBlocker(mode, true, false), "");
        EXPECT_NE(astcBc3ConfigBlocker(mode, false, false).find("not emulated on the GPU"),
                  std::string::npos);
        EXPECT_NE(astcBc3ConfigBlocker(mode, true, true).find("VulkanSnapshots"),
                  std::string::npos);
    }
}

// What initFeatures does with the setting: the host is asked only for a mode the configuration
// allows, and any "no" gives Off, the same mode =0 gives.
TEST(AstcBc3Policy, Resolve) {
    int asked = 0;
    int builds = 0;
    auto pipelineOk = [&]() {
        ++builds;
        return true;
    };
    auto hostOk = [&asked]() -> std::string {
        ++asked;
        return "";
    };
    auto hostLacks = [&asked]() -> std::string {
        ++asked;
        return "subgroupSize >= 16 (have 8)";
    };
    std::string blocker;
    bool hostRefused = true;

    // Unset: mode 2 on a host that can.
    auto def = astcBc3SettingFromEnv("");
    EXPECT_EQ(resolveAstcBc3Mode(def, true, false, hostOk, pipelineOk, &blocker, &hostRefused),
              AstcBc3Mode::ColorOnly);
    EXPECT_EQ(blocker, "");
    EXPECT_FALSE(hostRefused);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(builds, 1);

    // Unset on a host that cannot: Off, said why, the host was asked.
    asked = 0;
    EXPECT_EQ(resolveAstcBc3Mode(def, true, false, hostLacks, pipelineOk, &blocker, &hostRefused),
              AstcBc3Mode::Off);
    EXPECT_EQ(blocker, "this GPU lacks: subgroupSize >= 16 (have 8)");
    EXPECT_TRUE(hostRefused);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(builds, 1);

    EXPECT_EQ(resolveAstcBc3Mode(def, true, false, hostOk, [] { return false; }, &blocker,
                                 &hostRefused),
              AstcBc3Mode::Off);
    EXPECT_EQ(blocker, "AstcToBc3 compute pipeline creation failed");
    EXPECT_TRUE(hostRefused);

    // =0: Off without asking the host at all, even on one that could.
    asked = 0;
    const auto off = astcBc3SettingFromEnv("0");
    EXPECT_EQ(resolveAstcBc3Mode(off, true, false, hostOk, pipelineOk, &blocker, &hostRefused),
              AstcBc3Mode::Off);
    EXPECT_EQ(blocker, "");
    EXPECT_FALSE(hostRefused);
    // An unknown value: the same.
    EXPECT_EQ(resolveAstcBc3Mode(astcBc3SettingFromEnv("yes"), true, false, hostOk, pipelineOk,
                                 &blocker, &hostRefused),
              AstcBc3Mode::Off);
    EXPECT_EQ(blocker, "");
    EXPECT_EQ(asked, 0);

    // CPU decoding / no emulation, and VulkanSnapshots: Off before the host is asked.
    for (const auto& s : {def, astcBc3SettingFromEnv("1"), astcBc3SettingFromEnv("2")}) {
        EXPECT_EQ(resolveAstcBc3Mode(s, false, false, hostOk, pipelineOk, &blocker, &hostRefused),
                  AstcBc3Mode::Off);
        EXPECT_NE(blocker, "");
        EXPECT_FALSE(hostRefused);
        EXPECT_EQ(resolveAstcBc3Mode(s, true, true, hostOk, pipelineOk, &blocker, &hostRefused),
                  AstcBc3Mode::Off);
        EXPECT_NE(blocker.find("VulkanSnapshots"), std::string::npos);
        EXPECT_FALSE(hostRefused);
    }
    EXPECT_EQ(asked, 0);
    EXPECT_EQ(builds, 1);

    // =1 and =2 mean what they did.
    EXPECT_EQ(resolveAstcBc3Mode(astcBc3SettingFromEnv("1"), true, false, hostOk, pipelineOk,
                                 &blocker, &hostRefused),
              AstcBc3Mode::All);
    EXPECT_EQ(resolveAstcBc3Mode(astcBc3SettingFromEnv("2"), true, false, hostOk, pipelineOk,
                                 &blocker, &hostRefused),
              AstcBc3Mode::ColorOnly);
    // No host check given: refused, never on by accident.
    EXPECT_EQ(resolveAstcBc3Mode(def, true, false, nullptr, pipelineOk, &blocker, &hostRefused),
              AstcBc3Mode::Off);
    EXPECT_TRUE(hostRefused);
    EXPECT_EQ(builds, 3);
}

// The startup line, word for word (problem reports and the device test scripts go by it).
TEST(AstcBc3Policy, ModeLine) {
    EXPECT_FALSE(astcBc3ModeWarning(astcBc3SettingFromEnv(""), true));
    EXPECT_FALSE(astcBc3ModeWarning(astcBc3SettingFromEnv("0"), false));
    EXPECT_TRUE(astcBc3ModeWarning(astcBc3SettingFromEnv("yes"), false));
    for (const auto* env : {"1", "2"}) {
        EXPECT_TRUE(astcBc3ModeWarning(astcBc3SettingFromEnv(env), true));
        EXPECT_FALSE(astcBc3ModeWarning(astcBc3SettingFromEnv(env), false));
    }
    const std::string two =
        "MAS: GPU ASTC emulation, ASTC BC3 mode 2 (only SRGB colour textures that are safe as BC3, "
        "the rest RGBA8)";
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv(""), AstcBc3Mode::ColorOnly, ""),
              two + ", from the default (ANDROID_EMU_VK_ASTC_BC3 unset)");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv("2"), AstcBc3Mode::ColorOnly, ""),
              two + ", from ANDROID_EMU_VK_ASTC_BC3=2");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv("0"), AstcBc3Mode::Off, ""),
              "MAS: GPU ASTC emulation, ASTC BC3 mode 0 (off), from ANDROID_EMU_VK_ASTC_BC3=0");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv("1"), AstcBc3Mode::All, ""),
              "MAS: GPU ASTC emulation, ASTC BC3 mode 1 (every ASTC image, 0.43.0 behaviour), "
              "from ANDROID_EMU_VK_ASTC_BC3=1");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv("yes"), AstcBc3Mode::Off, ""),
              "MAS: GPU ASTC emulation, ASTC BC3 mode 0 (off), ANDROID_EMU_VK_ASTC_BC3=yes is not "
              "0, 1 or 2 and is taken as 0");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv(""), AstcBc3Mode::Off,
                              "this GPU lacks: textureCompressionBC"),
              "MAS: GPU ASTC emulation, ASTC BC3 mode 0 (off), from the default "
              "(ANDROID_EMU_VK_ASTC_BC3 unset); mode 2 not used: this GPU lacks: "
              "textureCompressionBC");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv("1"), AstcBc3Mode::Off,
                              "ASTC is not emulated on the GPU"),
              "MAS: GPU ASTC emulation, ASTC BC3 mode 0 (off), from ANDROID_EMU_VK_ASTC_BC3=1; "
              "mode 1 not used: ASTC is not emulated on the GPU");
    EXPECT_EQ(astcBc3ModeLine(astcBc3SettingFromEnv("2"), AstcBc3Mode::Off,
                              "AstcToBc3 compute pipeline creation failed"),
              "MAS: GPU ASTC emulation, ASTC BC3 mode 0 (off), from ANDROID_EMU_VK_ASTC_BC3=2; "
              "mode 2 not used: AstcToBc3 compute pipeline creation failed");
}

TEST(AstcBc3Policy, OffDecodesEverythingToRgba8) {
    for (const auto& f : allAstcFormats()) {
        for (VkFormat format : {
                 f
                 .unorm, f
                 .srgb
             }) {
            const auto d = decideAstcBc3(AstcBc3Mode::Off, colourTexture(format));
            EXPECT_FALSE(d.bc3);
            EXPECT_EQ(d.reason, AstcBc3Reason::ModeOff);
        }
    }
}

// =1 must stay what 0.43.0 did: every ASTC image, also UNORM, 3D, 1D, arrays and attachments.
TEST(AstcBc3Policy, ModeAllIsTheOldBehaviour) {
    for (const auto& f : allAstcFormats()) {
        for (VkFormat format : {
                 f
                 .unorm, f
                 .srgb
             }) {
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

AstcBc3Reason colorOnly(const AstcBc3ImageDesc& image) {
    const auto d = decideAstcBc3(AstcBc3Mode::ColorOnly, image);
    EXPECT_EQ(d.bc3, d.reason == AstcBc3Reason::Transcoded);
    return d.reason;
}

// =2 with ANDROID_EMU_VK_ASTC_BC3_EXCLUDE_EDGES=1.
AstcBc3Reason colorOnlyExcludingEdges(const AstcBc3ImageDesc& image) {
    AstcBc3Options options;
    options.excludeEdgeBlocks = true;
    const auto d = decideAstcBc3(AstcBc3Mode::ColorOnly, image, options);
    EXPECT_EQ(d.bc3, d.reason == AstcBc3Reason::Transcoded);
    return d.reason;
}

// =2 keeps everything that is not a plain sampled texture in RGBA8.
TEST(AstcBc3Policy, ColorOnlyNeedsAPlainSampledImage) {
    const VkFormat f
    = VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
    EXPECT_EQ(colorOnly(colourTexture(f)), AstcBc3Reason::Transcoded);

    auto image = colourTexture(f);
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::Transcoded);
    for (VkImageUsageFlags extra :
         {VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
          VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
          VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT}) {
        image = colourTexture(f);
        image.usage |= extra;
        EXPECT_EQ(colorOnly(image), AstcBc3Reason::Usage) << extra;
    }
    for (VkImageCreateFlags flag :
         {VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
          VK_IMAGE_CREATE_SPARSE_BINDING_BIT, VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT,
          VK_IMAGE_CREATE_EXTENDED_USAGE_BIT, VK_IMAGE_CREATE_ALIAS_BIT}) {
        image = colourTexture(f);
        image.flags = flag;
        EXPECT_EQ(colorOnly(image), AstcBc3Reason::Flags) << flag;
    }
    image = colourTexture(f);
    image.hasFormatList = true;
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::FormatList);
    image = colourTexture(f);
    image.tiling = VK_IMAGE_TILING_LINEAR;
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::Tiling);
    image = colourTexture(f);
    image.samples = VK_SAMPLE_COUNT_4_BIT;
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::Samples);
}

// Star Rail's ASTC 4x4 3D images (and any 1D image) stay RGBA8 with =2, in every format.
TEST(AstcBc3Policy, ColorOnlyKeeps3DAnd1DInRgba8) {
    for (const auto& f : allAstcFormats()) {
        for (VkFormat format : {
                 f
                 .unorm, f
                 .srgb
             }) {
            auto image = colourTexture(format, 32, 32);
            image.mipLevels = 1;
            image.extent.depth = 32;
            image.imageType = VK_IMAGE_TYPE_3D;
            EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::ColorOnly, image).bc3) << format;
            image.extent = {64, 1, 1};
            image.imageType = VK_IMAGE_TYPE_1D;
            EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::ColorOnly, image).bc3) << format;
        }
    }
    auto image = colourTexture(VK_FORMAT_ASTC_4x4_SRGB_BLOCK, 32, 32);
    image.mipLevels = 1;
    image.extent.depth = 32;
    image.imageType = VK_IMAGE_TYPE_3D;
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::NotImage2D);
}

TEST(AstcBc3Policy, ColorOnlyNeedsOneLayer) {
    const VkFormat f
    = VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    auto image = colourTexture(f, 256, 256);
    for (uint32_t layers : {2u, 6u, 16u, 2048u}) {
        image.arrayLayers = layers;
        EXPECT_EQ(colorOnly(image), AstcBc3Reason::MultiLayer) << layers;
    }
    // A cube map: 6 layers and the cube flag; the layer count is reported first.
    image.arrayLayers = 6;
    image.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::MultiLayer);
    image = colourTexture(f, 256, 256);
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::Transcoded);
}

// Brute force, for the shader without its clamp (what ANDROID_EMU_VK_ASTC_BC3_EXCLUDE_EDGES=1
// guards against): do the pixels the BC3 shader decodes for the BC3 blocks of the level (all of
// [0, 4 * ceil(w / 4))) all fall in an ASTC block that exists ([0, ceil(w / B)) blocks)?
bool simulatedInside(uint32_t w, uint32_t h, uint32_t bw, uint32_t bh) {
    const uint32_t astcCols = (w + bw - 1) / bw, astcRows = (h + bh - 1) / bh;
    for (uint32_t x = 0; x < (w + 3) / 4 * 4; ++x) {
        if (x / bw >= astcCols) return false;
    }
    for (uint32_t y = 0; y < (h + 3) / 4 * 4; ++y) {
        if (y / bh >= astcRows) return false;
    }
    return true;
}

TEST(AstcBc3Policy, EdgeBlocksMatchTheShaderFootprint) {
    for (const auto& f : allAstcFormats()) {
        for (uint32_t w = 1; w <= 130; ++w) {
            for (uint32_t h : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 9u, 10u, 17u, 30u, 64u, 100u}) {
                EXPECT_EQ(astcBc3BlocksInsideAstcGrid({w, h, 1}, 1,
                                                      {
                                                          f
                                                          .w, f
                                                          .h
                                                      }),
                          simulatedInside(w, h, f.w, f.h))
                    << w << "x" << h << " block " << f
                .w << "x" << f
                .h;
            }
        }
    }
}

TEST(AstcBc3Policy, EdgeBlocksKnownSizes) {
    // Widths 1..64 that read past the ASTC blocks (cause-data.md 2.4, computed there offline).
    auto failing = [](uint32_t bw) {
        std::vector<uint32_t> out;
        for (uint32_t w = 1; w <= 64; ++w) {
            if (!astcBc3BlocksInsideAstcGrid({w, 4, 1}, 1, {bw, 4})) out.push_back(w);
        }
        return out;
    };
    EXPECT_TRUE(failing(4).empty());
    EXPECT_TRUE(failing(8).empty());
    EXPECT_TRUE(failing(12).empty());
    EXPECT_EQ(failing(6), (std::vector<uint32_t>{5, 6, 17, 18, 29, 30, 41, 42, 53, 54}));
    EXPECT_EQ(failing(10), (std::vector<uint32_t>{9, 10, 29, 30, 49, 50}));
    const auto five = failing(5);
    for (uint32_t w : {5u, 9u, 10u, 13u, 14u, 15u, 25u, 29u, 30u, 33u, 34u, 35u, 45u}) {
        EXPECT_NE(std::find(five.begin(), five.end(), w), five.end()) << w;
    }
    // Power-of-two sizes never fail, with their whole mip chain, for any block size.
    for (const auto& f : allAstcFormats()) {
        for (uint32_t s = 1; s <= 4096; s *= 2) {
            auto image = colourTexture(f.srgb, s, s);
            EXPECT_TRUE(astcBc3BlocksInsideAstcGrid(image.extent, image.mipLevels, {
                f
                .w, f
                .h
            })) << s;
            EXPECT_EQ(colorOnly(image), AstcBc3Reason::Transcoded) << f
            .srgb << " " << s;
        }
    }
    // A level further down the chain can fail although level 0 passes: 96x96 with 6x6 blocks
    // passes at 96, 48, 24 and 12 but not at 6.
    EXPECT_TRUE(astcBc3BlocksInsideAstcGrid({96, 96, 1}, 4, {6, 6}));
    EXPECT_FALSE(astcBc3BlocksInsideAstcGrid({96, 96, 1}, 5, {6, 6}));
    // That image is transcoded (the shader clamps), and kept RGBA8 only with the way back.
    auto image = colourTexture(VK_FORMAT_ASTC_6x6_SRGB_BLOCK, 96, 96);
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::Transcoded);
    EXPECT_EQ(colorOnlyExcludingEdges(image), AstcBc3Reason::EdgeBlocks);
    // 1920x1080 with 8x8 blocks is fine either way.
    image = colourTexture(VK_FORMAT_ASTC_8x8_SRGB_BLOCK, 1920, 1080);
    EXPECT_EQ(colorOnly(image), AstcBc3Reason::Transcoded);
    EXPECT_EQ(colorOnlyExcludingEdges(image), AstcBc3Reason::Transcoded);
    EXPECT_FALSE(astcBc3BlocksInsideAstcGrid({16, 16, 1}, 1, {0, 0}));
}

// The shader's clamp (decodeRGBA(): texelPos = min(texelPos, mipSize - 1)), position by position
// over everything a level's dispatch covers (ceil(w / 8) workgroups of 8 pixels, so also whole
// 4x4 blocks past the image): every pixel read is inside the level, so inside an ASTC block that
// exists; pixels inside the image read themselves; the ones past it read the last column / row.
TEST(AstcBc3Policy, ClampedReadsStayInsideTheLevel) {
    for (const auto& f : allAstcFormats()) {
        for (uint32_t size = 1; size <= 300; ++size) {
            const uint32_t astcBlocks = (size + f.w - 1) / f.w;
            const uint32_t dispatched = (size + 7) / 8 * 8;
            for (uint32_t pos = 0; pos < dispatched; ++pos) {
                const uint32_t src = astcBc3SourceTexel(pos, size);
                ASSERT_LT(src, size) << pos << " of " << size;
                ASSERT_LT(src / f.w, astcBlocks) << pos << " of " << size << " block " << f.w;
                ASSERT_EQ(src, pos < size ? pos : size - 1) << pos << " of " << size;
            }
        }
    }
}

// The sizes the old rule kept out (cause-data.md 2.4 and the 11-29 run: Endfield's 925 SRGB
// images / 224 MB of "edge") are transcoded now, at every mip level; the way back restores the
// old decision exactly, and only for =2.
TEST(AstcBc3Policy, ColorOnlyTranscodesSizesThatAreNotMultiplesOfFour) {
    uint32_t keptOutBefore = 0;
    for (const auto& f : allAstcFormats()) {
        for (uint32_t w : {5u, 6u, 9u, 10u, 30u, 96u, 100u, 250u, 1000u, 1366u}) {
            for (uint32_t h : {5u, 6u, 17u, 96u, 750u}) {
                const auto image = colourTexture(f.srgb, w, h);
                const bool inside =
                    astcBc3BlocksInsideAstcGrid(image.extent, image.mipLevels, {f.w, f.h});
                EXPECT_EQ(colorOnly(image), AstcBc3Reason::Transcoded) << w << "x" << h;
                EXPECT_EQ(colorOnlyExcludingEdges(image),
                          inside ? AstcBc3Reason::Transcoded : AstcBc3Reason::EdgeBlocks)
                    << w << "x" << h;
                keptOutBefore += !inside;
                // =1 and =0 do not look at the option.
                AstcBc3Options exclude;
                exclude.excludeEdgeBlocks = true;
                EXPECT_TRUE(decideAstcBc3(AstcBc3Mode::All, image, exclude).bc3);
                EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::Off, image, exclude).bc3);
            }
        }
    }
    EXPECT_GT(keptOutBefore, 0u);  // the list above does hit the old rule
}

TEST(AstcBc3Policy, ParseExcludeEdges) {
    bool exclude = true;
    EXPECT_TRUE(parseAstcBc3ExcludeEdges("", &exclude));
    EXPECT_FALSE(exclude);
    EXPECT_TRUE(parseAstcBc3ExcludeEdges("0", &exclude));
    EXPECT_FALSE(exclude);
    EXPECT_TRUE(parseAstcBc3ExcludeEdges("1", &exclude));
    EXPECT_TRUE(exclude);
    for (const char* bad : {"yes", "true", "2", " 1"}) {
        exclude = true;
        EXPECT_FALSE(parseAstcBc3ExcludeEdges(bad, &exclude)) << bad;
        EXPECT_FALSE(exclude) << bad;
    }
}

TEST(AstcBc3Policy, ColorOnlyKeepsUnormInRgba8) {
    for (const auto& f : allAstcFormats()) {
        EXPECT_EQ(colorOnly(colourTexture(f.unorm)), AstcBc3Reason::UnormFormat) << f
        .unorm;
        EXPECT_EQ(colorOnly(colourTexture(f.srgb)), AstcBc3Reason::Transcoded) << f
        .srgb;
    }
}

// Every format / image type the 11-28 and 11-29 logs showed for Honkai: Star Rail (sr) and
// Arknights: Endfield (ef), as the games create them (2D textures with a full mip chain), and
// what each mode gives. ETC2 / EAC are listed because the 11-29 notes thought =1 had transcoded
// them.
TEST(AstcBc3Policy, FormatsSeenInTheGames) {
    struct Case {
        const char* seenIn;
        VkFormat format;
        VkImageType type;
        bool bc3WithAll;
        AstcBc3Reason withColorOnly;
    };
    const AstcBc3Reason T = AstcBc3Reason::Transcoded, U = AstcBc3Reason::UnormFormat,
                        N = AstcBc3Reason::NotAstc, D = AstcBc3Reason::NotImage2D;
    const Case cases[] = {
        {"sr ef", VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_IMAGE_TYPE_2D, true, U},
        {"sr", VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_IMAGE_TYPE_3D, true, U},
        {"(3D SRGB)", VK_FORMAT_ASTC_4x4_SRGB_BLOCK, VK_IMAGE_TYPE_3D, true, D},
        {"ef", VK_FORMAT_ASTC_4x4_SRGB_BLOCK, VK_IMAGE_TYPE_2D, true, T},
        {"ef", VK_FORMAT_ASTC_5x5_UNORM_BLOCK, VK_IMAGE_TYPE_2D, true, U},
        {"ef", VK_FORMAT_ASTC_5x5_SRGB_BLOCK, VK_IMAGE_TYPE_2D, true, T},
        {"sr ef", VK_FORMAT_ASTC_6x6_UNORM_BLOCK, VK_IMAGE_TYPE_2D, true, U},
        {"sr ef", VK_FORMAT_ASTC_6x6_SRGB_BLOCK, VK_IMAGE_TYPE_2D, true, T},
        {"sr", VK_FORMAT_ASTC_8x8_UNORM_BLOCK, VK_IMAGE_TYPE_2D, true, U},
        {"sr", VK_FORMAT_ASTC_8x8_SRGB_BLOCK, VK_IMAGE_TYPE_2D, true, T},
        {"sr", VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, VK_IMAGE_TYPE_2D, false, N},
        {"sr", VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_IMAGE_TYPE_2D, false, N},
        {"sr", VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, VK_IMAGE_TYPE_2D, false, N},
        {"sr", VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, VK_IMAGE_TYPE_2D, false, N},
    };
    for (const auto& c : cases) {
        auto image = colourTexture(c.format, 512, 512);
        image.imageType = c.type;
        if (c.type == VK_IMAGE_TYPE_3D) {
            image.extent = {32, 32, 32};
            image.mipLevels = 1;
        }
        const auto off = decideAstcBc3(AstcBc3Mode::Off, image);
        const auto all = decideAstcBc3(AstcBc3Mode::All, image);
        const auto two = decideAstcBc3(AstcBc3Mode::ColorOnly, image);
        EXPECT_FALSE(off.bc3) << c.seenIn << " " << c.format;
        EXPECT_EQ(all.bc3, c.bc3WithAll) << c.seenIn << " " << c.format;
        EXPECT_EQ(two.reason, c.withColorOnly) << c.seenIn << " " << c.format << " " << c.type;
        EXPECT_EQ(two.bc3, c.withColorOnly == T);
        // The output format for each decision keeps the format's sRGB-ness.
        if (isAstcLdr(c.format)) {
            const bool srgb = isAstcLdrSrgb(c.format);
            EXPECT_EQ(astcOutputFormat(c.format, two.bc3),
                      two.bc3 ? (srgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK)
                              : (srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM));
        }
    }
}

AstcBc3Stats::Clock::time_point gFakeNow{};
AstcBc3Stats::Clock::time_point fakeNow() { return gFakeNow; }

std::string withoutWall(std::string line) { return line.substr(0, line.find(" wall=")); }

TEST(AstcBc3Stats, CountsByPathSrgbAndReason) {
    AstcBc3Stats stats(fakeNow);
    EXPECT_EQ(withoutWall(stats.summaryLine(AstcBc3Mode::ColorOnly, "w")),
              "MAS: astc-bc3 mode=2 bc3Srgb=0/0 bc3Unorm=0/0 rgba8Srgb=0/0 rgba8Unorm=0/0 "
              "rgba8Why=-");
    {
        AstcBc3StatsEntry a(&stats, true, true, AstcBc3Reason::Transcoded, 1000);
        AstcBc3StatsEntry b(&stats, true, true, AstcBc3Reason::Transcoded, 24);
        AstcBc3StatsEntry c(&stats, false, false, AstcBc3Reason::UnormFormat, 4000);
        AstcBc3StatsEntry d(&stats, false, true, AstcBc3Reason::MultiLayer, 600);
        AstcBc3StatsEntry e(&stats, false, true, AstcBc3Reason::EdgeBlocks, 7);
        EXPECT_EQ(withoutWall(stats.summaryLine(AstcBc3Mode::ColorOnly, "w")),
                  "MAS: astc-bc3 mode=2 bc3Srgb=2/1024 bc3Unorm=0/0 rgba8Srgb=2/607 "
                  "rgba8Unorm=1/4000 rgba8Why=unorm:1/4000,layers:1/600,edge:1/7");
        // Moving keeps one count; the moved-from entry no longer counts.
        AstcBc3StatsEntry moved(std::move(c));
        EXPECT_FALSE(c.counted());
        EXPECT_TRUE(moved.counted());
        AstcBc3StatsEntry assigned;
        assigned = std::move(moved);
        EXPECT_EQ(withoutWall(stats.summaryLine(AstcBc3Mode::ColorOnly, "w")),
                  "MAS: astc-bc3 mode=2 bc3Srgb=2/1024 bc3Unorm=0/0 rgba8Srgb=2/607 "
                  "rgba8Unorm=1/4000 rgba8Why=unorm:1/4000,layers:1/600,edge:1/7");
        // release() (CompressedImageInfo::destroy) and then the destructor count once.
        d.release();
        d.release();
    }
    EXPECT_EQ(withoutWall(stats.summaryLine(AstcBc3Mode::All, "w")),
              "MAS: astc-bc3 mode=1 bc3Srgb=0/0 bc3Unorm=0/0 rgba8Srgb=0/0 rgba8Unorm=0/0 "
              "rgba8Why=-");
    AstcBc3StatsEntry off(&stats, false, true, AstcBc3Reason::ModeOff, 5);
    EXPECT_EQ(withoutWall(stats.summaryLine(AstcBc3Mode::Off, "w")),
              "MAS: astc-bc3 mode=0 bc3Srgb=0/0 bc3Unorm=0/0 rgba8Srgb=1/5 rgba8Unorm=0/0 "
              "rgba8Why=off:1/5");
}

TEST(AstcBc3Stats, AtMostOneLineAMinuteAndOnlyAfterAChange) {
    gFakeNow = AstcBc3Stats::Clock::time_point{} + std::chrono::hours(1);
    AstcBc3Stats stats(fakeNow);
    EXPECT_EQ(stats.takeLine(AstcBc3Mode::ColorOnly), "");  // nothing yet
    AstcBc3StatsEntry a(&stats, true, true, AstcBc3Reason::Transcoded, 16);
    EXPECT_NE(stats.takeLine(AstcBc3Mode::ColorOnly), "");  // the first change: at once
    EXPECT_EQ(stats.takeLine(AstcBc3Mode::ColorOnly), "");  // no change since
    AstcBc3StatsEntry b(&stats, true, true, AstcBc3Reason::Transcoded, 16);
    gFakeNow += std::chrono::seconds(59);
    EXPECT_EQ(stats.takeLine(AstcBc3Mode::ColorOnly), "");  // changed, but not a minute yet
    gFakeNow += std::chrono::seconds(1);
    const std::string line = stats.takeLine(AstcBc3Mode::ColorOnly);
    EXPECT_NE(line.find("bc3Srgb=2/32 "), std::string::npos) << line;
    EXPECT_NE(line.find(" wall=20"), std::string::npos) << line;
    gFakeNow += std::chrono::minutes(5);
    EXPECT_EQ(stats.takeLine(AstcBc3Mode::ColorOnly), "");  // nothing changed for 5 minutes
    b.release();
    EXPECT_NE(stats.takeLine(AstcBc3Mode::ColorOnly).find("bc3Srgb=1/16 "), std::string::npos);
}

TEST(AstcBc3Stats, FirstSeenOncePerFormatTypeAndReason) {
    AstcBc3Stats stats(fakeNow);
    const VkFormat f
    = VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
    EXPECT_TRUE(stats.firstSeen(f, VK_IMAGE_TYPE_2D, AstcBc3Reason::Transcoded));
    EXPECT_FALSE(stats.firstSeen(f, VK_IMAGE_TYPE_2D, AstcBc3Reason::Transcoded));
    EXPECT_TRUE(stats.firstSeen(f, VK_IMAGE_TYPE_2D, AstcBc3Reason::MultiLayer));
    EXPECT_TRUE(stats.firstSeen(f, VK_IMAGE_TYPE_3D, AstcBc3Reason::NotImage2D));
    EXPECT_TRUE(stats.firstSeen(VK_FORMAT_ASTC_6x6_UNORM_BLOCK, VK_IMAGE_TYPE_2D,
                                AstcBc3Reason::UnormFormat));
    EXPECT_FALSE(stats.firstSeen(VK_FORMAT_ASTC_6x6_UNORM_BLOCK, VK_IMAGE_TYPE_2D,
                                 AstcBc3Reason::UnormFormat));
}

TEST(AstcBc3Stats, EveryReasonHasNames) {
    for (int i = 0; i <= static_cast<int>(AstcBc3Reason::EdgeBlocks); ++i) {
        const auto reason = static_cast<AstcBc3Reason>(i);
        EXPECT_STRNE(AstcBc3Stats::shortName(reason), "unknown") << i;
        EXPECT_STRNE(string_AstcBc3Reason(reason), "unknown") << i;
    }
    for (AstcBc3Mode mode : {AstcBc3Mode::Off, AstcBc3Mode::All, AstcBc3Mode::ColorOnly}) {
        EXPECT_STRNE(string_AstcBc3Mode(mode), "unknown");
    }
}

// ---------------------------------------------------------------------------------------------
// The BC3 encoder of shaders/astc_to_bc3.comp, transcribed line by line to C++ (float32, the same
// endpoint rule, look-up tables and bit packing; one 4x4 block, texel i = 4 * y + x is subgroup
// lane i of the cluster). The SPIR-V cannot be run here, so this checks the algorithm, not the
// compiled shader. GLSL round() is implementation-defined at .5; std::round is used.
struct Rgba {
    uint32_t r, g, b, a;
};
struct Bc3Block {
    uint32_t w[4];  // result.rgba of the shader
};

uint32_t bitfieldExtract(uint32_t v, int offset, int bits) {
    return (v >> offset) & ((1u << bits) - 1);
}
uint32_t pack565(const float c[3]) {
    const uint32_t r = static_cast<uint32_t>(std::round(c[0] * 31.0f / 255.0f));
    const uint32_t g = static_cast<uint32_t>(std::round(c[1] * 63.0f / 255.0f));
    const uint32_t b = static_cast<uint32_t>(std::round(c[2] * 31.0f / 255.0f));
    return (r << 11) | (g << 5) | b;
}

Bc3Block shaderEncode(const Rgba texels[16]) {
    // computeEndpoints
    uint32_t sum[3] = {0, 0, 0}, mn[3] = {255, 255, 255}, mx[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        const uint32_t c[3] = {texels[i].r, texels[i].g, texels[i].b};
        for (int k = 0; k < 3; ++k) {
            sum[k] += c[k];
            mn[k] = std::min(mn[k], c[k]);
            mx[k] = std::max(mx[k], c[k]);
        }
    }
    float minE[3], maxE[3];
    if (mn[0] == mx[0] && mn[1] == mx[1] && mn[2] == mx[2]) {
        for (int k = 0; k < 3; ++k) minE[k] = maxE[k] = static_cast<float>(mn[k]);
    } else {
        int avg[3];
        for (int k = 0; k < 3; ++k) avg[k] = static_cast<int>((sum[k] + 8) >> 4);
        int c1[3] = {0, 0, 0}, c2[3] = {0, 0, 0};  // rr rg rb, gg gb bb
        for (int i = 0; i < 16; ++i) {
            const int d[3] = {static_cast<int>(texels[i].r) - avg[0],
                              static_cast<int>(texels[i].g) - avg[1],
                              static_cast<int>(texels[i].b) - avg[2]};
            c1[0] += d[0] * d[0];
            c1[1] += d[0] * d[1];
            c1[2] += d[0] * d[2];
            c2[0] += d[1] * d[1];
            c2[1] += d[1] * d[2];
            c2[2] += d[2] * d[2];
        }
        const float m[3][3] = {{float(c1[0]), float(c1[1]), float(c1[2])},
                               {float(c1[1]), float(c2[0]), float(c2[1])},
                               {float(c1[2]), float(c2[1]), float(c2[2])}};
        float axis[3] = {float(mx[0] - mn[0]), float(mx[1] - mn[1]), float(mx[2] - mn[2])};
        for (int it = 0; it < 4; ++it) {
            float n[3];
            for (int r = 0; r < 3; ++r)
                n[r] = m[r][0] * axis[0] + m[r][1] * axis[1] + m[r][2] * axis[2];
            for (int r = 0; r < 3; ++r) axis[r] = n[r];
        }
        const float magn =
            std::max(std::max(std::fabs(axis[0]), std::fabs(axis[1])), std::fabs(axis[2]));
        if (magn < 4.0f) {
            axis[0] = 0.299f;
            axis[1] = 0.587f;
            axis[2] = 0.114f;
        } else {
            for (float& a : axis) a /= magn;
        }
        float dist[16], dmin = 0, dmax = 0;
        for (int i = 0; i < 16; ++i) {
            dist[i] = float(texels[i].r) * axis[0] + float(texels[i].g) * axis[1] +
                      float(texels[i].b) * axis[2];
            dmin = i ? std::min(dmin, dist[i]) : dist[i];
            dmax = i ? std::max(dmax, dist[i]) : dist[i];
        }
        int iMin = 0, iMax = 0;  // subgroupClusteredMax of the lane ids: the last one
        for (int i = 0; i < 16; ++i) {
            if (dist[i] == dmin) iMin = i;
            if (dist[i] == dmax) iMax = i;
        }
        const uint32_t* tmin = &texels[iMin].r;
        const uint32_t* tmax = &texels[iMax].r;
        for (int k = 0; k < 3; ++k) {
            minE[k] = float(tmin[k]);
            maxE[k] = float(tmax[k]);
        }
    }
    uint32_t ex = pack565(minE), ey = pack565(maxE);
    uint32_t colorIndices = 0;
    for (int i = 0; i < 16; ++i) {
        uint32_t index = 0;
        if (ex != ey) {
            const float line[3] = {maxE[0] - minE[0], maxE[1] - minE[1], maxE[2] - minE[2]};
            const float c[3] = {float(texels[i].r) - minE[0], float(texels[i].g) - minE[1],
                                float(texels[i].b) - minE[2]};
            const float x = (c[0] * line[0] + c[1] * line[1] + c[2] * line[2]) /
                            (line[0] * line[0] + line[1] * line[1] + line[2] * line[2]);
            const int idx = static_cast<int>(std::round(std::clamp(x * 3.0f, 0.0f, 3.0f)));
            index = bitfieldExtract(45u, idx * 2, 2);
        }
        if (ex > ey) index ^= 1;
        colorIndices |= index << (2 * i);
    }
    if (ex > ey) std::swap(ex, ey);
    // encodeAlpha
    uint32_t amin = 255, amax = 0;
    for (int i = 0; i < 16; ++i) {
        amin = std::min(amin, texels[i].a);
        amax = std::max(amax, texels[i].a);
    }
    uint32_t packed0 = 0, packed1 = 0;
    for (uint32_t t = 0; t < 16; ++t) {
        uint32_t index = 0;
        if (amin != amax) {
            const float x = float(texels[t].a - amin) / float(amax - amin);
            const int idx = static_cast<int>(std::round(std::clamp(x * 7.0f, 0.0f, 7.0f)));
            index = bitfieldExtract(36984433u, idx * 4, 3);
        }
        packed0 |= t < 5 ? 0 : (index << 29) >> (45 - 3 * t);
        packed1 |= t > 5 ? 0 : index << (3 * t + 16);
    }
    Bc3Block out;
    out.w[0] = (amax & 0xff) | ((amin & 0xff) << 8) | packed1;
    out.w[1] = packed0;
    out.w[2] = ey | (ex << 16);
    out.w[3] = colorIndices;
    return out;
}

// A plain BC3 decoder (the format as specified, not the shader).
void bc3Decode(const Bc3Block& b, Rgba out[16]) {
    const uint32_t a0 = b.w[0] & 0xff, a1 = (b.w[0] >> 8) & 0xff;
    uint32_t alpha[8] = {a0, a1};
    if (a0 > a1) {
        for (uint32_t i = 1; i < 7; ++i) alpha[i + 1] = ((7 - i) * a0 + i * a1 + 3) / 7;
    } else {
        for (uint32_t i = 1; i < 5; ++i) alpha[i + 1] = ((5 - i) * a0 + i * a1 + 2) / 5;
        alpha[6] = 0;
        alpha[7] = 255;
    }
    const uint64_t abits = (uint64_t(b.w[1]) << 32 | b.w[0]) >> 16;
    auto expand = [](uint32_t c, Rgba* o) {
        const uint32_t r = c >> 11, g = (c >> 5) & 63, bl = c & 31;
        o->r = (r << 3) | (r >> 2);
        o->g = (g << 2) | (g >> 4);
        o->b = (bl << 3) | (bl >> 2);
    };
    Rgba pal[4];
    expand(b.w[2] & 0xffff, &pal[0]);
    expand(b.w[2] >> 16, &pal[1]);
    // BC2 / BC3 colour blocks are always decoded in the 4-colour mode.
    pal[2] = {(2 * pal[0].r + pal[1].r + 1) / 3, (2 * pal[0].g + pal[1].g + 1) / 3,
              (2 * pal[0].b + pal[1].b + 1) / 3, 0};
    pal[3] = {(pal[0].r + 2 * pal[1].r + 1) / 3, (pal[0].g + 2 * pal[1].g + 1) / 3,
              (pal[0].b + 2 * pal[1].b + 1) / 3, 0};
    for (int i = 0; i < 16; ++i) {
        out[i] = pal[(b.w[3] >> (2 * i)) & 3];
        out[i].a = alpha[(abits >> (3 * i)) & 7];
    }
}

uint32_t maxAbsDiff(const Rgba a[16], const Rgba b[16], bool alpha) {
    uint32_t m = 0;
    for (int i = 0; i < 16; ++i) {
        auto d = [](uint32_t x, uint32_t y) { return x > y ? x - y : y - x; };
        m = std::max({m, d(a[i].r, b[i].r), d(a[i].g, b[i].g), d(a[i].b, b[i].b)});
        if (alpha) m = std::max(m, d(a[i].a, b[i].a));
    }
    return m;
}

uint32_t lcg(uint32_t* s) { return *s = *s * 1664525u + 1013904223u; }

TEST(AstcToBc3Encoder, ConstantBlocks) {
    uint32_t seed = 1;
    for (int n = 0; n < 2000; ++n) {
        const uint32_t v = lcg(&seed);
        Rgba t[16], d[16];
        for (auto& x : t) x = {v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255};
        const Bc3Block b = shaderEncode(t);
        bc3Decode(b, d);
        // 565 quantization only: <= 4 for 5 bits, <= 2 for 6 bits; alpha exact.
        for (int i = 0; i < 16; ++i) {
            EXPECT_LE(std::abs(int(d[i].r) - int(t[i].r)), 4);
            EXPECT_LE(std::abs(int(d[i].g) - int(t[i].g)), 2);
            EXPECT_LE(std::abs(int(d[i].b) - int(t[i].b)), 4);
            EXPECT_EQ(d[i].a, t[i].a);
        }
    }
}

// Two colours that 565 holds exactly come back exactly, whichever order the endpoints get.
TEST(AstcToBc3Encoder, TwoExactColours) {
    auto exact = [](uint32_t r5, uint32_t g6, uint32_t b5) {
        return Rgba{(r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2), 255};
    };
    uint32_t seed = 7;
    for (int n = 0; n < 2000; ++n) {
        const Rgba c0 = exact(lcg(&seed) % 32, lcg(&seed) % 64, lcg(&seed) % 32);
        const Rgba c1 = exact(lcg(&seed) % 32, lcg(&seed) % 64, lcg(&seed) % 32);
        Rgba t[16], d[16];
        for (int i = 0; i < 16; ++i) t[i] = (lcg(&seed) >> 16) & 1 ? c0 : c1;
        bc3Decode(shaderEncode(t), d);
        EXPECT_EQ(maxAbsDiff(t, d, true), 0u) << n;
    }
}

// The encoder works on the stored values: no sRGB curve anywhere, so SRGB and UNORM images
// encode the same bytes and the sampler's own sRGB decode (BC3_SRGB views) is the only one.
// A grey ramp therefore stays a ramp with errors only from the 4-point quantization.
TEST(AstcToBc3Encoder, GreyRampHasNoTransferCurve) {
    Rgba t[16], d[16];
    for (int i = 0; i < 16; ++i)
        t[i] = {uint32_t(64 + 8 * i), uint32_t(64 + 8 * i), uint32_t(64 + 8 * i), uint32_t(16 * i)};
    bc3Decode(shaderEncode(t), d);
    int64_t signedSum = 0;
    for (int i = 0; i < 16; ++i) signedSum += int(d[i].g) - int(t[i].g);
    // 120 over 4 points 40 apart: at most half a step, plus the 5-bit endpoint rounding.
    EXPECT_LE(maxAbsDiff(t, d, false), 24u);
    EXPECT_LE(std::abs(signedSum), 16 * 4);  // no brightness shift
    for (int i = 0; i < 16; ++i) EXPECT_LE(std::abs(int(d[i].a) - int(t[i].a)), 18);  // 240 / 14
}

TEST(AstcToBc3Encoder, Colour0IsNotBelowColour1AndAlphaPackingIsRight) {
    uint32_t seed = 3;
    for (int n = 0; n < 20000; ++n) {
        Rgba t[16], d[16];
        for (auto& x : t) {
            const uint32_t v = lcg(&seed);
            x = {v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255};
        }
        const Bc3Block b = shaderEncode(t);
        EXPECT_GE(b.w[2] & 0xffff, b.w[2] >> 16);  // colour0 >= colour1: never BC1's 3-colour mode
        // Alpha: endpoints are the block's max and min, each index the nearest of 8 levels.
        bc3Decode(b, d);
        uint32_t amin = 255, amax = 0;
        for (auto& x : t) amin = std::min(amin, x.a), amax = std::max(amax, x.a);
        EXPECT_EQ(b.w[0] & 0xff, amax);
        EXPECT_EQ((b.w[0] >> 8) & 0xff, amin);
        for (int i = 0; i < 16; ++i) {
            EXPECT_LE(std::abs(int(d[i].a) - int(t[i].a)), int(amax - amin) / 14 + 1) << n;
        }
    }
}

// What =2 avoids: three unrelated channels in one block (a mask or an id map) cannot be
// represented by one colour line, while the same values in alpha would come back exactly.
TEST(AstcToBc3Encoder, IndependentChannelsAreLost) {
    Rgba t[16], d[16];
    for (int i = 0; i < 16; ++i) {
        const uint32_t x = i % 4, y = i / 4;
        t[i] = {x < 2 ? 255u : 0u, y < 2 ? 255u : 0u, (x + y) % 2 ? 255u : 0u, 255};
    }
    bc3Decode(shaderEncode(t), d);
    EXPECT_GE(maxAbsDiff(t, d, false), 128u);
}

// The edge block of a level whose width is 4n + 1 (one column inside the image), as the shader
// builds it: lane i reads pixel (astcBc3SourceTexel(x, 1), y). With the clamp the block only
// holds the inside column's two exact colours, which come back exactly; with the old unclamped
// read the 12 lanes past the edge got the ASTC error colour (magenta, from the all-zero block a
// robust read returns), which takes an endpoint and leaves the inside pixels approximated.
TEST(AstcToBc3Encoder, EdgeBlockRepeatsTheLastColumn) {
    auto exact = [](uint32_t r5, uint32_t g6, uint32_t b5) {
        return Rgba{(r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2), 255};
    };
    uint32_t seed = 11;
    uint32_t worstClamped = 0, worstUnclamped = 0;
    for (int n = 0; n < 500; ++n) {
        Rgba column[4];
        const Rgba c0 = exact(lcg(&seed) % 32, lcg(&seed) % 64, lcg(&seed) % 32);
        const Rgba c1 = exact(lcg(&seed) % 32, lcg(&seed) % 64, lcg(&seed) % 32);
        for (auto& c : column) c = (lcg(&seed) >> 16) & 1 ? c0 : c1;
        Rgba clamped[16], unclamped[16], d[16];
        for (uint32_t i = 0; i < 16; ++i) {
            const uint32_t x = i % 4, y = i / 4;
            clamped[i] = column[y];
            ASSERT_EQ(astcBc3SourceTexel(x, 1), 0u);
            unclamped[i] = x == 0 ? column[y] : Rgba{255, 0, 255, 255};
        }
        auto insideError = [&](const Rgba block[16]) {
            bc3Decode(shaderEncode(block), d);
            uint32_t m = 0;
            for (uint32_t y = 0; y < 4; ++y) {
                const Rgba& a = d[4 * y];
                const Rgba& b = column[y];
                auto diff = [](uint32_t p, uint32_t q) { return p > q ? p - q : q - p; };
                m = std::max({m, diff(a.r, b.r), diff(a.g, b.g), diff(a.b, b.b), diff(a.a, b.a)});
            }
            return m;
        };
        worstClamped = std::max(worstClamped, insideError(clamped));
        worstUnclamped = std::max(worstUnclamped, insideError(unclamped));
    }
    EXPECT_EQ(worstClamped, 0u);
    EXPECT_GT(worstUnclamped, 32u);
}

TEST(AstcBc3Policy, PossibleForFormat) {
    for (const auto& f : allAstcFormats()) {
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::Off, f.srgb));
        EXPECT_TRUE(astcBc3PossibleForFormat(AstcBc3Mode::All, f.srgb));
        EXPECT_TRUE(astcBc3PossibleForFormat(AstcBc3Mode::All, f.unorm));
        EXPECT_TRUE(astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f.srgb));
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f.unorm));
    }
    for (VkFormat f : etc2EacFormats()) {
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::All, f));
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f));
    }
}

TEST(AstcBc3Policy, Etc2AndEacAreNeverTranscoded) {
    for (AstcBc3Mode mode : {AstcBc3Mode::Off, AstcBc3Mode::All, AstcBc3Mode::ColorOnly}) {
        for (VkFormat f : etc2EacFormats()) {
            const auto d = decideAstcBc3(mode, colourTexture(f));
            EXPECT_FALSE(d.bc3) << f;
            EXPECT_EQ(d.reason, AstcBc3Reason::NotAstc) << f;
        }
    }
}

// Roughly what the RTX 4070 SUPER here reports (subgroup size control: 32..32).
AstcBc3HostCaps goodHost() {
    AstcBc3HostCaps c;
    c.instanceApiVersion = VK_API_VERSION_1_1;
    c.deviceApiVersion = VK_API_VERSION_1_3;
    c.subgroupPropertiesKnown = true;
    c.subgroupSize = 32;
    c.subgroupStages = VK_SHADER_STAGE_ALL;
    c.subgroupOperations = 0xff;
    c.minSubgroupSize = 32;
    c.textureCompressionBC = true;
    const VkFormatFeatureFlags bc =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    c.bc3UnormFeatures = bc;
    c.bc3SrgbFeatures = bc;
    c.rgba32uiFeatures = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    c.bc3UnormImage = true;
    c.bc3SrgbImage = true;
    return c;
}

TEST(AstcBc3Policy, HostCheck) {
    EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::All, goodHost()), "");
    EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::ColorOnly, goodHost()), "");
    // Off needs nothing, not even a GPU that has anything.
    EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::Off, AstcBc3HostCaps{}), "");
    // Subgroups of 64 with a minimum of 32 (the AMD iGPU here) are fine.
    auto c = goodHost();
    c.minSubgroupSize = 32;
    c.subgroupSize = 64;
    EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::ColorOnly, c), "");
    // Exactly 16 is enough.
    c = goodHost();
    c.minSubgroupSize = 16;
    c.subgroupSize = 16;
    EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::ColorOnly, c), "");
    // =2 never makes a BC3_UNORM image.
    c = goodHost();
    c.bc3UnormFeatures = 0;
    c.bc3UnormImage = false;
    EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::ColorOnly, c), "");
    EXPECT_NE(astcBc3MissingHostSupport(AstcBc3Mode::All, c).find("BC3_UNORM"), std::string::npos);

    // Each missing piece alone refuses both modes and names itself.
    struct Case {
        const char* expect;
        void (*breakIt)(AstcBc3HostCaps*);
    };
    const Case cases[] = {
        {"Vulkan 1.1", [](AstcBc3HostCaps* h) { h->instanceApiVersion = VK_API_VERSION_1_0; }},
        {"Vulkan 1.1", [](AstcBc3HostCaps* h) { h->deviceApiVersion = VK_API_VERSION_1_0; }},
        {"subgroup properties", [](AstcBc3HostCaps* h) { h->subgroupPropertiesKnown = false; }},
        {"subgroupSize >= 16 (have 8)", [](AstcBc3HostCaps* h) { h->subgroupSize = 8; }},
        {"subgroupSize >= 16 (have 4)", [](AstcBc3HostCaps* h) { h->subgroupSize = 4; }},
        {"subgroups in compute",
         [](AstcBc3HostCaps* h) { h->subgroupStages = VK_SHADER_STAGE_FRAGMENT_BIT; }},
        {"subgroup basic",
         [](AstcBc3HostCaps* h) { h->subgroupOperations &= ~VK_SUBGROUP_FEATURE_BASIC_BIT; }},
        {"subgroup shuffle",
         [](AstcBc3HostCaps* h) { h->subgroupOperations &= ~VK_SUBGROUP_FEATURE_SHUFFLE_BIT; }},
        {"subgroup clustered",
         [](AstcBc3HostCaps* h) { h->subgroupOperations &= ~VK_SUBGROUP_FEATURE_CLUSTERED_BIT; }},
        {"minSubgroupSize 8", [](AstcBc3HostCaps* h) { h->minSubgroupSize = 8; }},
        // Old drivers (no subgroup size control, not 1.3): not known, refused.
        {"minSubgroupSize (Vulkan 1.3 or VK_EXT_subgroup_size_control)",
         [](AstcBc3HostCaps* h) { h->minSubgroupSize = 0; }},
        // Intel: 8..32, refused also when it reports subgroupSize 32.
        {"minSubgroupSize 8",
         [](AstcBc3HostCaps* h) {
             h->subgroupSize = 32;
             h->minSubgroupSize = 8;
         }},
        {"BC3_SRGB sampled, filtered, blitted from",
         [](AstcBc3HostCaps* h) { h->bc3SrgbFeatures &= ~VK_FORMAT_FEATURE_BLIT_SRC_BIT; }},
        // No BC at all (the features come back 0).
        {"BC3_SRGB sampled",
         [](AstcBc3HostCaps* h) {
             h->textureCompressionBC = false;
             h->bc3SrgbFeatures = 0;
             h->bc3UnormFeatures = 0;
             h->bc3SrgbImage = false;
             h->bc3UnormImage = false;
         }},
        {"textureCompressionBC", [](AstcBc3HostCaps* h) { h->textureCompressionBC = false; }},
        {"BC3_SRGB sampled",
         [](AstcBc3HostCaps* h) {
             h->bc3SrgbFeatures &= ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
         }},
        {"BC3_SRGB sampled",
         [](AstcBc3HostCaps* h) { h->bc3SrgbFeatures &= ~VK_FORMAT_FEATURE_TRANSFER_DST_BIT; }},
        {"BC3_SRGB storage", [](AstcBc3HostCaps* h) { h->bc3SrgbImage = false; }},
        {"R32G32B32A32_UINT", [](AstcBc3HostCaps* h) { h->rgba32uiFeatures = 0; }},
    };
    for (const auto& k : cases) {
        for (AstcBc3Mode mode : {AstcBc3Mode::All, AstcBc3Mode::ColorOnly}) {
            auto h = goodHost();
            k.breakIt(&h);
            const std::string missing = astcBc3MissingHostSupport(mode, h);
            EXPECT_NE(missing.find(k.expect), std::string::npos)
                << k.expect << " / got: " << missing;
        }
    }
    // Several at once are all listed, "; " separated (one log line).
    AstcBc3HostCaps none;
    const std::string all = astcBc3MissingHostSupport(AstcBc3Mode::All, none);
    for (const char* what : {"Vulkan 1.1", "subgroup properties", "textureCompressionBC",
                             "BC3_SRGB", "BC3_UNORM", "R32G32B32A32_UINT"}) {
        EXPECT_NE(all.find(what), std::string::npos) << what;
    }
    EXPECT_NE(all.find("; "), std::string::npos);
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
    ci.flags = 0;
    VkExternalMemoryImageCreateInfo external = {
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, 0};
    list.pNext = &external;
    EXPECT_EQ(colorOnly(astcBc3ImageDesc(ci)), AstcBc3Reason::Transcoded);
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    EXPECT_EQ(colorOnly(astcBc3ImageDesc(ci)), AstcBc3Reason::ExternalMemory);
    EXPECT_TRUE(decideAstcBc3(AstcBc3Mode::All, astcBc3ImageDesc(ci)).bc3);
}

}  // namespace
}  // namespace vk
}  // namespace host
}  // namespace gfxstream
