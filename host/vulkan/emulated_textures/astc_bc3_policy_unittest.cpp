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

// MAS local (ModAVD/ModAVD#254): tests for the per-image ASTC -> BC3 / BC7 decision and encoders.

#include <gtest/gtest.h>

#include "emulated_textures/astc_bc3_policy.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "emulated_textures/astc_bc3_stats.h"
#include "emulated_textures/shaders/decompression_shaders.h"
#include "emulated_textures/testing/astc_to_bc7_reference.h"
#include "emulated_textures/testing/bc7_split_vectors.h"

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
// the formats handled by those shaders.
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

TEST(AstcBc3Policy, FormatsAndDefault) {
    for (const auto& f : allAstcFormats()) {
        EXPECT_TRUE(isAstcLdrUnorm(f.unorm));
        EXPECT_FALSE(isAstcLdrSrgb(f.unorm));
        EXPECT_TRUE(isAstcLdrSrgb(f.srgb));
        EXPECT_FALSE(isAstcLdrUnorm(f.srgb));
        EXPECT_EQ(astcBlockExtent(f.srgb).width, f.w);
        EXPECT_EQ(astcBlockExtent(f.srgb).height, f.h);
        EXPECT_EQ(astcOutputFormat(f.unorm, AstcOutput::Rgba8), VK_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(astcOutputFormat(f.unorm, AstcOutput::Bc3), VK_FORMAT_R8G8B8A8_UNORM);
        EXPECT_EQ(astcOutputFormat(f.unorm, AstcOutput::Bc7), VK_FORMAT_BC7_UNORM_BLOCK);
        EXPECT_EQ(astcOutputFormat(f.srgb, AstcOutput::Rgba8), VK_FORMAT_R8G8B8A8_SRGB);
        EXPECT_EQ(astcOutputFormat(f.srgb, AstcOutput::Bc3), VK_FORMAT_BC3_SRGB_BLOCK);
        EXPECT_EQ(astcOutputFormat(f.srgb, AstcOutput::Bc7), VK_FORMAT_BC7_SRGB_BLOCK);
        const auto color = colourTexture(f.srgb);
        EXPECT_EQ(decideAstcBc3(kAstcBc3DefaultMode, color).output, AstcOutput::Bc7);
        EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::Off, color).transcoded());
        EXPECT_EQ(decideAstcBc3(AstcBc3Mode::ColorOnly, color).output, AstcOutput::Bc3);
        const auto data = decideAstcBc3(AstcBc3Mode::ColorOnly, colourTexture(f.unorm));
        EXPECT_FALSE(data.transcoded());
        EXPECT_EQ(data.reason, AstcBc3Reason::UnormFormat);
        EXPECT_TRUE(astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f.srgb));
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f.unorm));
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::Off, f.srgb));
    }
    for (auto f : etc2EacFormats()) {
        EXPECT_EQ(decideAstcBc3(AstcBc3Mode::ColorOnly, colourTexture(f)).reason,
                  AstcBc3Reason::NotAstc);
        EXPECT_EQ(decideAstcBc3(AstcBc3Mode::Bc7, colourTexture(f)).reason, AstcBc3Reason::NotAstc);
        for (auto output : {AstcOutput::Rgba8, AstcOutput::Bc3, AstcOutput::Bc7})
            EXPECT_EQ(astcOutputFormat(f, output), f);
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::ColorOnly, f));
        EXPECT_FALSE(astcBc3PossibleForFormat(AstcBc3Mode::Bc7, f));
    }
}

TEST(AstcBc3Policy, Bc7ModeAlsoTakesUnormOfEveryBlockSize) {
    for (const auto& f : allAstcFormats()) {
        const auto color = decideAstcBc3(AstcBc3Mode::Bc7, colourTexture(f.srgb));
        EXPECT_EQ(color.output, AstcOutput::Bc7);
        EXPECT_EQ(color.reason, AstcBc3Reason::Transcoded);
        EXPECT_TRUE(astcBc3PossibleForFormat(AstcBc3Mode::Bc7, f.srgb));

        const auto data = decideAstcBc3(AstcBc3Mode::Bc7, colourTexture(f.unorm));
        EXPECT_EQ(data.output, AstcOutput::Bc7) << f.w << "x" << f.h;
        EXPECT_EQ(data.reason, AstcBc3Reason::TranscodedUnorm);
        EXPECT_TRUE(astcBc3PossibleForFormat(AstcBc3Mode::Bc7, f.unorm));
        EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::Off, colourTexture(f.unorm)).transcoded());
    }
}

// The atlases of ModAVD/ModAVD#1066: 4096x4096, 5x5 UNORM, one level, created by ANGLE.
TEST(AstcBc3Policy, LargeAtlasesWithSmallBlocksAreStoredAsBc7) {
    auto atlas = colourTexture(VK_FORMAT_ASTC_5x5_UNORM_BLOCK, 4096, 4096);
    atlas.mipLevels = 1;
    atlas.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    EXPECT_EQ(decideAstcBc3(kAstcBc3DefaultMode, atlas).output, AstcOutput::Bc7);
    EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::Off, atlas).transcoded());
}

TEST(AstcBc3Policy, OnlyZeroTwoAndThreeAreValidExplicitModes) {
    const auto unset = astcBc3SettingFromEnv("");
    EXPECT_EQ(unset.mode, AstcBc3Mode::Bc7);
    EXPECT_EQ(unset.source, AstcBc3ModeSource::Default);
    EXPECT_EQ(astcBc3SettingFromEnv("0").source, AstcBc3ModeSource::Env);
    EXPECT_EQ(astcBc3SettingFromEnv("0").mode, AstcBc3Mode::Off);
    EXPECT_EQ(astcBc3SettingFromEnv("2").mode, AstcBc3Mode::ColorOnly);
    EXPECT_EQ(astcBc3SettingFromEnv("3").mode, AstcBc3Mode::Bc7);
    EXPECT_NE(astcBc3ModeLine(astcBc3SettingFromEnv("3"), AstcBc3Mode::Off, "test")
                  .find("mode 3 not used: test"),
              std::string::npos);
    for (const char* bad : {"1", "4", "true", "02", " 2", "2 ", "33"}) {
        const auto parsed = astcBc3SettingFromEnv(bad);
        EXPECT_EQ(parsed.mode, AstcBc3Mode::Off) << bad;
        EXPECT_EQ(parsed.source, AstcBc3ModeSource::EnvUnknown) << bad;
        EXPECT_NE(astcBc3ModeLine(parsed, AstcBc3Mode::Off, "").find("not 0, 2 or 3"),
                  std::string::npos);
    }
}

// Modes 2 and 3 with a format that they transcode.
class AstcBc3ImageRules : public testing::TestWithParam<std::pair<AstcBc3Mode, VkFormat>> {};
INSTANTIATE_TEST_SUITE_P(
    Modes, AstcBc3ImageRules,
    testing::Values(std::pair{AstcBc3Mode::ColorOnly, VK_FORMAT_ASTC_5x5_SRGB_BLOCK},
                    std::pair{AstcBc3Mode::Bc7, VK_FORMAT_ASTC_5x5_SRGB_BLOCK},
                    std::pair{AstcBc3Mode::Bc7, VK_FORMAT_ASTC_4x4_UNORM_BLOCK},
                    std::pair{AstcBc3Mode::Bc7, VK_FORMAT_ASTC_8x8_UNORM_BLOCK}));

TEST_P(AstcBc3ImageRules, RequireOrdinary2DSingleLayerSampledImages) {
    const auto [mode, format] = GetParam();
    const auto good = colourTexture(format, 63, 23);
    EXPECT_TRUE(decideAstcBc3(mode, good).transcoded());
    auto noBc3 = [mode = mode](const auto& image, AstcBc3Reason reason) {
        const auto d = decideAstcBc3(mode, image);
        EXPECT_FALSE(d.transcoded());
        EXPECT_EQ(d.reason, reason);
    };
    for (auto type : {VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_3D}) {
        auto image = good;
        image.imageType = type;
        noBc3(image, AstcBc3Reason::NotImage2D);
    }
    auto image = good;
    image.arrayLayers = 2;
    noBc3(image, AstcBc3Reason::MultiLayer);
    image = good;
    image.arrayLayers = 6;
    image.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    noBc3(image, AstcBc3Reason::MultiLayer);
    for (auto flags :
         {VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, VK_IMAGE_CREATE_SPARSE_BINDING_BIT,
          VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT}) {
        image = good;
        image.flags = flags;
        noBc3(image, AstcBc3Reason::Flags);
        image.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        noBc3(image, AstcBc3Reason::Flags);
    }
    for (auto usage : {VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_USAGE_STORAGE_BIT,
                       VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                       VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT}) {
        image = good;
        image.usage |= usage;
        noBc3(image, AstcBc3Reason::Usage);
    }
    image = good;
    image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    noBc3(image, AstcBc3Reason::Usage);
    image = good;
    image.tiling = VK_IMAGE_TILING_LINEAR;
    noBc3(image, AstcBc3Reason::Tiling);
    image = good;
    image.samples = VK_SAMPLE_COUNT_4_BIT;
    noBc3(image, AstcBc3Reason::Samples);
}

// The area counts, because that is what the shader works through.
TEST(AstcBc3Policy, Bc7ModeKeepsVeryLargeImagesAsRgba8) {
    const struct {
        uint32_t w, h;
        bool allowed;
    } sizes[] = {
        {4096, 4096, true},   {8192, 4096, true},    {8192, 8192, true},
        {4096, 16384, true},  {8193, 8192, false},   {8192, 8193, false},
        {16384, 8192, false}, {65536, 65536, false},  // 2^32 texels
    };
    for (VkFormat format : {VK_FORMAT_ASTC_8x8_SRGB_BLOCK, VK_FORMAT_ASTC_8x8_UNORM_BLOCK,
                            VK_FORMAT_ASTC_5x5_UNORM_BLOCK}) {
        for (const auto& s : sizes) {
            const auto d = decideAstcBc3(AstcBc3Mode::Bc7, colourTexture(format, s.w, s.h));
            EXPECT_EQ(d.output, s.allowed ? AstcOutput::Bc7 : AstcOutput::Rgba8)
                << s.w << "x" << s.h;
            EXPECT_EQ(d.reason == AstcBc3Reason::TooLarge, !s.allowed) << s.w << "x" << s.h;
        }
    }
    // Mode 2 has no such limit.
    const auto color = colourTexture(VK_FORMAT_ASTC_8x8_SRGB_BLOCK, 16384, 16384);
    EXPECT_EQ(decideAstcBc3(AstcBc3Mode::ColorOnly, color).output, AstcOutput::Bc3);
}

// Every work group of a mip level is dispatched once, in tiles of a limited size.
TEST(AstcBc3Policy, TilesCoverEveryWorkGroupOnce) {
    const struct {
        uint32_t w, h, tiles;
    } sizes[] = {{1, 1, 1},       {8, 9, 1},       {2048, 2048, 1}, {2049, 2048, 2},
                 {2048, 2056, 2}, {4096, 4096, 4}, {5000, 2047, 3}, {8192, 8192, 16},
                 {16384, 4, 8}};
    for (const auto& s : sizes) {
        const uint32_t groupsX = (s.w + 7) / 8, groupsY = (s.h + 7) / 8;
        std::vector<int> count(size_t{groupsX} * groupsY);
        uint32_t tiles = 0;
        forEachAstcBcTile(s.w, s.h, [&](uint32_t x, uint32_t y, uint32_t countX, uint32_t countY) {
            ++tiles;
            EXPECT_LE(countX * 8, kAstcBcTileSize);
            EXPECT_LE(countY * 8, kAstcBcTileSize);
            ASSERT_LE(x + countX, groupsX);
            ASSERT_LE(y + countY, groupsY);
            for (uint32_t j = y; j < y + countY; ++j)
                for (uint32_t i = x; i < x + countX; ++i) ++count[size_t{j} * groupsX + i];
        });
        EXPECT_EQ(tiles, s.tiles) << s.w << "x" << s.h;
        EXPECT_TRUE(std::all_of(count.begin(), count.end(), [](int n) { return n == 1; }))
            << s.w << "x" << s.h;
    }
}

TEST(AstcBc3Policy, MipEdgesClampToActualTexelBounds) {
    for (const auto& f : allAstcFormats()) {
        for (auto size : {1u, 2u, 3u, 4u, 5u, 7u, 11u, 63u, 65u, 257u}) {
            EXPECT_TRUE(decideAstcBc3(AstcBc3Mode::ColorOnly, colourTexture(f.srgb, size, size))
                            .transcoded());
            for (auto m = size; m; m >>= 1) {
                for (uint32_t x = 0; x < ((m + 7) & ~7u); ++x) {
                    const auto texel = astcBc3SourceTexel(x, m);
                    EXPECT_EQ(texel, std::min(x, m - 1));
                    EXPECT_LT(texel / f.w, (m + f.w - 1) / f.w);
                    EXPECT_LT(texel / f.h, (m + f.h - 1) / f.h);
                }
            }
        }
    }
}

// The shader gets the exact size of a mip level from the number of ASTC blocks and the base Z work
// group. See getMipSize() in astc_to_bc3.comp and astc_to_bc7.comp.
TEST(AstcBc3Policy, BaseWorkGroupCompletesTheMipSize) {
    for (const auto& f : allAstcFormats()) {
        for (uint32_t width = 1; width <= 300; ++width) {
            const uint32_t height = 301 - width;
            const uint32_t z = astcBc3BaseGroupZ(width, height, {f.w, f.h});
            EXPECT_LT(z, 65535u);  // the lowest maxComputeWorkGroupCount that Vulkan allows
            const uint32_t blocksX = (width + f.w - 1) / f.w, blocksY = (height + f.h - 1) / f.h;
            EXPECT_EQ((blocksX - 1) * f.w + (z & 0xf) + 1, width);
            EXPECT_EQ((blocksY - 1) * f.h + (z >> 4) + 1, height);
        }
    }
}

// A guest's VkDevice can be older than the one that the host check looked at.
TEST(AstcBc3Policy, DevicesWithoutDispatchBaseStayOnRgba8) {
    const auto image = colourTexture(VK_FORMAT_ASTC_5x5_SRGB_BLOCK);
    for (auto mode : {AstcBc3Mode::ColorOnly, AstcBc3Mode::Bc7}) {
        EXPECT_TRUE(decideAstcBc3(mode, image, nullptr, true).transcoded());
        const auto d = decideAstcBc3(mode, image, nullptr, false);
        EXPECT_FALSE(d.transcoded());
        EXPECT_EQ(d.reason, AstcBc3Reason::NoDispatchBase);
    }
    EXPECT_EQ(decideAstcBc3(AstcBc3Mode::Off, image, nullptr, false).reason, AstcBc3Reason::ModeOff);
}

AstcBc3Stats::Clock::time_point fakeStatsTime;
AstcBc3Stats::Clock::time_point fakeStatsNow() { return fakeStatsTime; }

TEST(AstcBc3Stats, SummaryUsesExternalModeNumbers) {
    AstcBc3Stats stats;
    auto off = stats.summaryLine(AstcBc3Mode::Off, "fixed");
    auto colorOnly = stats.summaryLine(AstcBc3Mode::ColorOnly, "fixed");
    EXPECT_NE(off.find("astc-bc3 mode=0 "), std::string::npos);
    EXPECT_NE(colorOnly.find("astc-bc3 mode=2 "), std::string::npos);
    EXPECT_EQ(colorOnly.find("astc-bc3 mode=1 "), std::string::npos);
}

TEST(AstcBc3Stats, DiagnosticsTrackLiveImagesAndLimitSummaries) {
    fakeStatsTime = AstcBc3Stats::Clock::time_point{};
    AstcBc3Stats s(fakeStatsNow);
    EXPECT_TRUE(s.takeLine(AstcBc3Mode::Off).empty());
    EXPECT_TRUE(s.firstSeen(VK_FORMAT_ASTC_5x5_SRGB_BLOCK, VK_IMAGE_TYPE_2D,
                            AstcBc3Reason::Transcoded));
    EXPECT_FALSE(s.firstSeen(VK_FORMAT_ASTC_5x5_SRGB_BLOCK, VK_IMAGE_TYPE_2D,
                             AstcBc3Reason::Transcoded));
    EXPECT_TRUE(s.firstSeen(VK_FORMAT_ASTC_5x5_UNORM_BLOCK, VK_IMAGE_TYPE_2D,
                            AstcBc3Reason::UnormFormat));
    {
        AstcBc3StatsEntry bc3(&s, true, VK_FORMAT_ASTC_5x5_SRGB_BLOCK,
                              AstcBc3Reason::Transcoded, 64);
        EXPECT_NE(s.takeLine(AstcBc3Mode::ColorOnly).find("bc3Srgb=1/64"), std::string::npos);
        AstcBc3StatsEntry rgba(&s, false, VK_FORMAT_ASTC_5x5_UNORM_BLOCK,
                               AstcBc3Reason::UnormFormat, 256);
        EXPECT_TRUE(s.takeLine(AstcBc3Mode::ColorOnly).empty());
        auto moved = std::move(rgba);
        fakeStatsTime += std::chrono::minutes(1);
        const auto line = s.takeLine(AstcBc3Mode::ColorOnly);
        EXPECT_NE(line.find("bc3Srgb=1/64"), std::string::npos);
        EXPECT_NE(line.find("rgba8Unorm=1/256"), std::string::npos);
        EXPECT_NE(line.find("unorm:1/256"), std::string::npos);
        EXPECT_NE(line.find("VK_FORMAT_ASTC_5x5_SRGB_BLOCK=1/64(BC3),0/0(RGBA8)"),
                  std::string::npos);
        EXPECT_NE(line.find("VK_FORMAT_ASTC_5x5_UNORM_BLOCK=0/0(BC3),1/256(RGBA8)"),
                  std::string::npos);
        EXPECT_EQ(line.find("bc7"), std::string::npos);
    }
    fakeStatsTime += std::chrono::minutes(1);
    const auto after = s.takeLine(AstcBc3Mode::ColorOnly);
    EXPECT_NE(after.find("bc3Srgb=0/0"), std::string::npos);
    EXPECT_NE(after.find("rgba8Unorm=0/0"), std::string::npos);
    EXPECT_TRUE(s.takeLine(AstcBc3Mode::ColorOnly).empty());
}

TEST(AstcBc3Stats, Bc7ModeCountsUnderItsOwnName) {
    AstcBc3Stats s;
    AstcBc3StatsEntry color(&s, true, VK_FORMAT_ASTC_4x4_SRGB_BLOCK, AstcBc3Reason::Transcoded, 16);
    AstcBc3StatsEntry data(&s, true, VK_FORMAT_ASTC_8x8_UNORM_BLOCK, AstcBc3Reason::TranscodedUnorm,
                           64);
    AstcBc3StatsEntry kept(&s, false, VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
                           AstcBc3Reason::MultiLayer, 256);
    AstcBc3StatsEntry large(&s, false, VK_FORMAT_ASTC_8x8_SRGB_BLOCK, AstcBc3Reason::TooLarge, 512);
    const auto line = s.summaryLine(AstcBc3Mode::Bc7, "fixed");
    for (const char* part : {"astc-bc3 mode=3 ", " bc7Srgb=1/16 ", " bc7Unorm=1/64 ",
                             " rgba8Srgb=1/512 ", " rgba8Unorm=1/256 ",
                             "rgba8Why=layers:1/256,tooLarge:1/512 ",
                             "VK_FORMAT_ASTC_8x8_UNORM_BLOCK=1/64(BC7),0/0(RGBA8)"}) {
        EXPECT_NE(line.find(part), std::string::npos) << part << " in " << line;
    }
    EXPECT_EQ(line.find("bc3Srgb"), std::string::npos);
    EXPECT_EQ(line.find("(BC3)"), std::string::npos);
}

AstcBc3HostCaps goodHost() {
    AstcBc3HostCaps c;
    c.instanceApiVersion = c.deviceApiVersion = VK_API_VERSION_1_3;
    c.subgroupPropertiesKnown = true;
    c.subgroupSize = 32;
    c.minSubgroupSize = 32;
    c.maxSubgroupSize = 64;
    c.subgroupStages = VK_SHADER_STAGE_COMPUTE_BIT;
    c.subgroupOperations =
        VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT |
        VK_SUBGROUP_FEATURE_CLUSTERED_BIT;
    c.textureCompressionBC = true;
    c.bcFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                   VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                   VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                   VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    c.rgba32uiFeatures = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    c.bcImage = true;
    return c;
}

TEST(AstcBc3Policy, HostCapsRequireEverySafetyCondition) {
    EXPECT_TRUE(astcBc3MissingHostSupport(AstcBc3Mode::ColorOnly, goodHost()).empty());
    EXPECT_TRUE(astcBc3MissingHostSupport(AstcBc3Mode::Bc7, goodHost()).empty());
    EXPECT_TRUE(astcBc3MissingHostSupport(AstcBc3Mode::Off, {}).empty());
    EXPECT_TRUE(astcBc3OutputFormats(AstcBc3Mode::Off).empty());
    EXPECT_EQ(astcBc3OutputFormats(AstcBc3Mode::ColorOnly),
              std::vector<VkFormat>{VK_FORMAT_BC3_SRGB_BLOCK});
    EXPECT_EQ(astcBc3OutputFormats(AstcBc3Mode::Bc7),
              (std::vector<VkFormat>{VK_FORMAT_BC7_SRGB_BLOCK, VK_FORMAT_BC7_UNORM_BLOCK}));
    using Change = void (*)(AstcBc3HostCaps&);
    const std::pair<Change, const char*> controls[] = {
        {[](AstcBc3HostCaps& c) { c.deviceApiVersion = VK_API_VERSION_1_0; }, "Vulkan 1.1"},
        {[](AstcBc3HostCaps& c) { c.instanceApiVersion = VK_API_VERSION_1_0; }, "Vulkan 1.1"},
        {[](AstcBc3HostCaps& c) { c.subgroupPropertiesKnown = false; }, "subgroup properties"},
        {[](AstcBc3HostCaps& c) { c.minSubgroupSize = 0; }, "minSubgroupSize"},
        {[](AstcBc3HostCaps& c) { c.minSubgroupSize = 8; }, "at least 16"},
        {[](AstcBc3HostCaps& c) { c.subgroupSize = 8; }, "subgroupSize"},
        {[](AstcBc3HostCaps& c) { c.subgroupStages = 0; }, "subgroups in compute"},
        {[](AstcBc3HostCaps& c) { c.subgroupOperations = 0; }, "clustered"},
        {[](AstcBc3HostCaps& c) { c.textureCompressionBC = false; }, "textureCompressionBC"},
        {[](AstcBc3HostCaps& c) { c.bcFeatures &= ~VK_FORMAT_FEATURE_TRANSFER_DST_BIT; },
         "BC3_SRGB"},
        {[](AstcBc3HostCaps& c) { c.bcImage = false; }, "block texel view"},
        {[](AstcBc3HostCaps& c) { c.rgba32uiFeatures = 0; }, "R32G32B32A32_UINT"},
    };
    for (const auto& [change, missing] : controls) {
        auto host = goodHost();
        change(host);
        EXPECT_NE(astcBc3MissingHostSupport(AstcBc3Mode::ColorOnly, host).find(missing),
                  std::string::npos) << missing;
        const std::string missingBc7 = astcBc3MissingHostSupport(AstcBc3Mode::Bc7, host);
        EXPECT_FALSE(missingBc7.empty()) << missing;
        EXPECT_EQ(missingBc7.find("BC3"), std::string::npos) << missingBc7;
    }
}

// What the drivers for PCs report as {subgroupSize, minSubgroupSize, maxSubgroupSize}, and others.
TEST(AstcBc3Policy, Bc7ModeOnlyRunsWithSubgroupsOf16To64Lanes) {
    const struct {
        uint32_t size, min, max;
        bool allowed;
    } hosts[] = {
        {64, 32, 64, true},    // AMD RDNA
        {64, 64, 64, true},    // AMD GCN
        {32, 32, 32, true},    // NVIDIA
        {16, 16, 32, true},    // Intel Xe2
        {32, 8, 32, false},    // older Intel: may run compute shaders with 8 lanes
        {8, 8, 8, false},      // CPU drivers
        {4, 4, 4, false},      // the same
        {64, 64, 128, false},  // a workgroup of 64 can't fill 128 lanes
        {128, 128, 128, false}, {32, 0, 0, false},  // unknown
    };
    for (const auto& h : hosts) {
        auto host = goodHost();
        host.subgroupSize = h.size;
        host.minSubgroupSize = h.min;
        host.maxSubgroupSize = h.max;
        EXPECT_EQ(astcBc3MissingHostSupport(AstcBc3Mode::Bc7, host).empty(), h.allowed)
            << h.size << " " << h.min << " " << h.max;
    }
}

TEST(AstcBc3Policy, RequiresGpuNoSnapshotsAndSuccessfulHostProbe) {
    std::string blocker;
    bool refused = false;
    bool probeSucceeded = true;
    int calls = 0;
    auto host = [&] {
        ++calls;
        return probeSucceeded ? std::string() : std::string("test compute pipeline");
    };
    auto decide = [&](const char* value, bool gpu, bool snapshots) {
        return resolveAstcBc3Mode(astcBc3SettingFromEnv(value), gpu, snapshots, host,
                                 &blocker, &refused);
    };
    EXPECT_EQ(decide("0", true, false), AstcBc3Mode::Off);
    EXPECT_EQ(decide("1", true, false), AstcBc3Mode::Off);
    EXPECT_EQ(decide("", false, false), AstcBc3Mode::Off);
    EXPECT_EQ(decide("", true, true), AstcBc3Mode::Off);
    EXPECT_EQ(decide("2", false, false), AstcBc3Mode::Off);
    EXPECT_EQ(decide("2", true, true), AstcBc3Mode::Off);
    EXPECT_EQ(calls, 0);
    EXPECT_FALSE(blocker.empty());
    EXPECT_FALSE(refused);
    EXPECT_EQ(decide("2", true, false), AstcBc3Mode::ColorOnly);
    EXPECT_EQ(blocker, "");
    EXPECT_EQ(calls, 1);
    probeSucceeded = false;
    EXPECT_EQ(decide("2", true, false), AstcBc3Mode::Off);
    EXPECT_TRUE(refused);
    EXPECT_NE(blocker.find("compute pipeline"), std::string::npos);
    EXPECT_EQ(calls, 2);
    // Mode 3 and the default fall back to RGBA8 for the same reasons, never to mode 2.
    EXPECT_EQ(decide("", true, false), AstcBc3Mode::Off);
    EXPECT_TRUE(refused);
    EXPECT_EQ(decide("3", true, false), AstcBc3Mode::Off);
    EXPECT_TRUE(refused);
    EXPECT_EQ(calls, 4);
    probeSucceeded = true;
    EXPECT_EQ(decide("3", false, false), AstcBc3Mode::Off);
    EXPECT_EQ(decide("3", true, true), AstcBc3Mode::Off);
    EXPECT_EQ(calls, 4);
    EXPECT_EQ(decide("3", true, false), AstcBc3Mode::Bc7);
    EXPECT_EQ(decide("", true, false), AstcBc3Mode::Bc7);
    EXPECT_EQ(blocker, "");
}

TEST_P(AstcBc3ImageRules, CreateInfoChainNotAssumedOrdinary) {
    const auto [mode, format] = GetParam();
    VkImageFormatListCreateInfo list = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
    };
    auto create = VkImageCreateInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &list,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {65, 17, 1},
        .mipLevels = 6,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    auto decide = [&, mode = mode] { return decideAstcBc3(mode, astcBc3ImageDesc(create)); };
    // An empty list says nothing.
    EXPECT_TRUE(decide().transcoded());
    // Formats that the BC image has no view for, alone and next to a good one.
    for (auto bad : {VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_ASTC_12x12_SRGB_BLOCK,
                     VK_FORMAT_ASTC_8x8_SFLOAT_BLOCK, VK_FORMAT_UNDEFINED}) {
        const VkFormat formats[] = {format, bad};
        list.viewFormatCount = 2;
        list.pViewFormats = formats;
        EXPECT_EQ(decide().reason, AstcBc3Reason::CreateChain) << bad;
    }
    // Anything else in the chain, also behind a good list.
    VkExternalMemoryImageCreateInfo external = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
    };
    list.viewFormatCount = 1;
    list.pViewFormats = &create.format;
    EXPECT_TRUE(decide().transcoded());
    list.pNext = &external;
    EXPECT_EQ(decide().reason, AstcBc3Reason::CreateChain);
    create.pNext = &external;
    EXPECT_EQ(decide().reason, AstcBc3Reason::CreateChain);
    create.pNext = nullptr;
    EXPECT_TRUE(decide().transcoded());
}

// What ANGLE creates for the ASTC textures of a GLES game.
TEST(AstcBc3Policy, OnlyBc7ModeTakesImagesWithUnormAndSrgbViews) {
    for (const auto& f : allAstcFormats()) {
        for (auto format : {f.unorm, f.srgb}) {
            const VkFormat views[] = {format, format == f.unorm ? f.srgb : f.unorm};
            const VkImageFormatListCreateInfo list = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
                .viewFormatCount = 2,
                .pViewFormats = views,
            };
            const VkImageCreateInfo create = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .pNext = &list,
                .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
                .imageType = VK_IMAGE_TYPE_2D,
                .format = format,
                .extent = {2048, 2048, 1},
                .mipLevels = 1,
                .arrayLayers = 1,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .tiling = VK_IMAGE_TILING_OPTIMAL,
                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            };
            const AstcBc3ImageDesc image = astcBc3ImageDesc(create);
            EXPECT_FALSE(image.hasCreateChain);
            const auto bc7 = decideAstcBc3(AstcBc3Mode::Bc7, image);
            EXPECT_EQ(bc7.transcoded(), astcBc3PossibleForFormat(AstcBc3Mode::Bc7, format));
            EXPECT_FALSE(decideAstcBc3(AstcBc3Mode::ColorOnly, image).transcoded());
            // Both views have the storage of the image: all BC7 or all RGBA8.
            for (auto view : views) {
                const VkFormat stored = astcOutputFormat(view, bc7.output);
                EXPECT_EQ(stored == VK_FORMAT_BC7_UNORM_BLOCK || stored == VK_FORMAT_BC7_SRGB_BLOCK,
                          bc7.transcoded());
            }
        }
    }
}

TEST_P(AstcBc3ImageRules, OutsideHostImageLimitsStaysOnRgba8) {
    const auto [mode, format] = GetParam();
    VkImageFormatProperties limits = {};
    limits.maxExtent = {128, 64, 1};
    limits.maxMipLevels = 7;
    limits.maxArrayLayers = 1;
    limits.sampleCounts = VK_SAMPLE_COUNT_1_BIT;
    auto image = colourTexture(format, 128, 64);
    image.mipLevels = 7;
    auto decide = [&, mode = mode] { return decideAstcBc3(mode, image, &limits); };
    EXPECT_TRUE(decide().transcoded());
    image.extent.width = 129;
    EXPECT_EQ(decide().reason, AstcBc3Reason::HostImageLimits);
    image.extent.width = 128;
    image.mipLevels = 8;
    EXPECT_EQ(decide().reason, AstcBc3Reason::HostImageLimits);
    image.mipLevels = 7;
    limits.sampleCounts = 0;
    EXPECT_EQ(decide().reason, AstcBc3Reason::HostImageLimits);
}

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

// Encodes and decodes a block with the BC7 encoder of shaders/astc_to_bc7.comp, transcribed to C++.
// The error must be the one that the encoder expected: then every bit is where it belongs.
bc7::Texels bc7RoundTrip(const bc7::Texels& in, std::set<int>* modes = nullptr) {
    uint32_t expected = 0;
    bc7::Texels out{};
    const int mode = bc7::decodeBlock(bc7::encodeBlock(in, &expected), &out);
    EXPECT_GE(mode, 0);
    if (modes) modes->insert(mode);
    uint32_t error = 0;
    for (int t = 0; t < 16; ++t)
        for (int c = 0; c < 4; ++c) error += (out[t][c] - in[t][c]) * (out[t][c] - in[t][c]);
    EXPECT_EQ(error, expected) << "mode " << mode;
    return out;
}

uint32_t maxAbsDiff(const bc7::Texels& a, const bc7::Texels& b) {
    uint32_t m = 0;
    for (int t = 0; t < 16; ++t)
        for (int c = 0; c < 4; ++c)
            m = std::max(m, std::max(a[t][c], b[t][c]) - std::min(a[t][c], b[t][c]));
    return m;
}

uint32_t randomByte(uint32_t* seed) { return lcg(seed) >> 24; }
bc7::UVec4 randomTexel(uint32_t* seed) {
    return {randomByte(seed), randomByte(seed), randomByte(seed), randomByte(seed)};
}

TEST(AstcToBc7Encoder, ConstantBlocksAreExact) {
    for (uint32_t v = 0; v < 256; ++v) {
        bc7::Texels t;
        t.fill({v, 255 - v, v ^ 0x55, v * 7 % 256});
        EXPECT_EQ(bc7RoundTrip(t), t) << v;
    }
}

TEST(AstcToBc7Encoder, FullyOpaqueAndFullyTransparentBlocksStaySo) {
    uint32_t seed = 5;
    std::set<int> modes;
    for (int n = 0; n < 4000; ++n) {
        const uint32_t alpha = n % 2 ? 255 : 0;
        const uint32_t range = 1 + randomByte(&seed);  // from flat blocks to noise
        bc7::Texels t;
        for (auto& texel : t) {
            texel = randomTexel(&seed);
            for (int c = 0; c < 3; ++c) texel[c] = 128 + texel[c] * range / 256 - range / 2;
            texel[3] = alpha;
        }
        for (const auto& texel : bc7RoundTrip(t, &modes)) EXPECT_EQ(texel[3], alpha);
        // Two colors with only odd (or even) values: a p-bit that suits them is wrong for alpha.
        const uint32_t lowBit = 1 - alpha % 2;
        for (auto& texel : t) {
            texel = t[lcg(&seed) >> 31];
            for (int c = 0; c < 3; ++c) texel[c] = (texel[c] & ~1u) | lowBit;
        }
        for (const auto& texel : bc7RoundTrip(t, &modes)) EXPECT_EQ(texel[3], alpha);
    }
    EXPECT_EQ(modes, (std::set<int>{1, 4, 5, 6, 7}));  // every mode was checked
}

// The texels of an ASTC block with one partition and one weight plane.
TEST(AstcToBc7Encoder, OneLineInRgbaIsAlmostLossless) {
    uint32_t seed = 9;
    for (int n = 0; n < 4000; ++n) {
        const auto e0 = randomTexel(&seed), e1 = randomTexel(&seed);
        bc7::Texels t;
        for (auto& texel : t) {
            const uint32_t w = lcg(&seed) >> 28 << 2;
            for (int c = 0; c < 4; ++c) texel[c] = (e0[c] * (64 - w) + e1[c] * w + 32) >> 6;
        }
        EXPECT_LE(maxAbsDiff(t, bc7RoundTrip(t)), 255u / 15 / 2);  // half of one of 15 steps
    }
}

// The texels of an ASTC block with two weight planes, for each channel that can be the separate
// one.
TEST(AstcToBc7Encoder, SeparateChannelKeepsItsOwnValues) {
    uint32_t seed = 13;
    for (int n = 0; n < 4000; ++n) {
        const auto e0 = randomTexel(&seed), e1 = randomTexel(&seed);
        bc7::Texels t;
        for (auto& texel : t) {
            texel = lcg(&seed) >> 31 ? e0 : e1;
            texel[n % 4] = lcg(&seed) >> 31 ? e0[n % 4] : e1[n % 4];
        }
        EXPECT_LE(maxAbsDiff(t, bc7RoundTrip(t)), 4u);  // rounded endpoints, no missing colors
    }
}

// The decoder, and with it the C++ tables, against blocks that another decoder has decoded.
TEST(Bc7Tables, DecoderAgreesWithMesaForEverySplit) {
    for (uint32_t splitId = 0; splitId < 64; ++splitId) {
        const auto& v = bc7::kSplitVectors[splitId];
        const bc7::Block block = {v.block[0], v.block[1], v.block[2], v.block[3]};
        const int mode = splitId % 2 ? 7 : 1;
        ASSERT_EQ(block[0] >> (mode + 1) & 63, splitId);
        bc7::Texels texels;
        ASSERT_EQ(bc7::decodeBlock(block, &texels), mode);
        for (int t = 0; t < 16; ++t) {
            const auto& c = texels[t];
            EXPECT_EQ(c[0] | c[1] << 8 | c[2] << 16 | c[3] << 24, v.texels[t])
                << "split " << splitId << " texel " << t;
        }
    }
}

// The arrays of 32-bit constants in a SPIR-V module.
std::vector<std::vector<uint32_t>> constantArrays(const uint32_t* code, size_t numWords) {
    constexpr uint32_t kOpConstant = 43, kOpConstantComposite = 44;
    constexpr size_t kHeaderWords = 5;
    std::map<uint32_t, uint32_t> constants;
    std::vector<std::vector<uint32_t>> arrays;
    for (size_t i = kHeaderWords, length; i < numWords; i += length) {
        const uint32_t opcode = code[i] & 0xffff;
        length = code[i] >> 16;
        if (length == 0 || i + length > numWords) break;
        if (opcode == kOpConstant && length == 4) constants[code[i + 2]] = code[i + 3];
        if (opcode != kOpConstantComposite) continue;
        std::vector<uint32_t> values;
        for (size_t k = i + 3; k < i + length; ++k) {
            const auto it = constants.find(code[k]);
            if (it != constants.end()) values.push_back(it->second);
        }
        if (values.size() == length - 3) arrays.push_back(values);
    }
    return arrays;
}

// The tables in the compiled shader against the C++ ones.
TEST(Bc7Tables, CompiledShaderHasTheSameTables) {
    const auto arrays = constantArrays(decompression_shaders::AstcToBc7_2D,
                                       std::size(decompression_shaders::AstcToBc7_2D));
    std::vector<uint32_t> subsets;  // the shader packs two of them into 32 bits
    for (int i = 0; i < 64; i += 2) {
        subsets.push_back(bc7::kSubsets[i] | bc7::kSubsets[i + 1] << 16);
    }
    const std::vector<uint32_t> anchors(std::begin(bc7::kSecondAnchor),
                                        std::end(bc7::kSecondAnchor));
    EXPECT_EQ(std::count(arrays.begin(), arrays.end(), subsets), 1);
    EXPECT_EQ(std::count(arrays.begin(), arrays.end(), anchors), 1);
}

// Two lines that have nothing in common, for every way to split the block.
TEST(AstcToBc7Encoder, EveryTwoSubsetSplitWorks) {
    for (uint32_t alpha : {255u, 100u}) {
        // Values that the indices of mode 1 (3 bits) and mode 7 (2 bits) can give.
        const uint32_t steps[4] = {0, 140, alpha == 255 ? 40u : 47u, alpha == 255 ? 100u : 93u};
        for (uint32_t splitId = 0; splitId < 64; ++splitId) {
            bc7::Texels t;
            uint32_t count[2] = {};
            for (uint32_t i = 0; i < 16; ++i) {
                const uint32_t subset = bc7::kSubsets[splitId] >> i & 1;
                const uint32_t v = steps[(count[subset]++) % 4];
                t[i] =
                    subset ? bc7::UVec4{250 - v, 20, v, 255} : bc7::UVec4{10, 20 + v, 240, alpha};
            }
            std::set<int> modes;
            EXPECT_LE(maxAbsDiff(t, bc7RoundTrip(t, &modes)), 4u) << splitId;
            EXPECT_EQ(modes, (std::set<int>{alpha == 255 ? 1 : 7})) << splitId;
        }
    }
}

// The same edge block as for BC3 above.
TEST(AstcToBc7Encoder, EdgeBlockRepeatsTheLastColumn) {
    uint32_t seed = 11;
    for (int n = 0; n < 500; ++n) {
        const auto c0 = randomTexel(&seed), c1 = randomTexel(&seed);
        bc7::Texels t;
        for (uint32_t y = 0; y < 4; ++y) {
            const auto& color = lcg(&seed) >> 31 ? c0 : c1;
            for (uint32_t x = 0; x < 4; ++x) t[4 * y + x] = color;
        }
        EXPECT_LE(maxAbsDiff(t, bc7RoundTrip(t)), 1u);
    }
}

}  // namespace
}  // namespace vk
}  // namespace host
}  // namespace gfxstream
