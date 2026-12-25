// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "host-depth-capture.h"

namespace gfxstream::host::vk {
namespace {

using namespace depth_classifier;
using modavd::capture_v4::DepthConvention;

TEST(DepthClassifierTest, StripsTransientAndSanitizesLazyBits) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_D32_SFLOAT;
    ci.extent = {1382, 778, 1};
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;

    EXPECT_TRUE(prepareTrackedDepthImageCreateInfo(ci));
    EXPECT_EQ(ci.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, 0u);
    EXPECT_NE(ci.usage & VK_IMAGE_USAGE_SAMPLED_BIT, 0u);
    EXPECT_NE(ci.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT, 0u);

    VkImageCreateInfo small{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    small.imageType = VK_IMAGE_TYPE_2D;
    small.format = VK_FORMAT_D24_UNORM_S8_UINT;
    small.extent = {128, 128, 1};
    small.samples = VK_SAMPLE_COUNT_1_BIT;
    small.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    EXPECT_FALSE(prepareTrackedDepthImageCreateInfo(small));
    EXPECT_NE(small.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, 0u);

    const VkMemoryPropertyFlags masked = sanitizeDepthMemoryPropertyFlags(
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
    EXPECT_EQ(masked, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
}

TEST(DepthClassifierTest, RejectsShadowMapsAndZeroDrawPassesPrefersEndfieldScene) {
    DepthPassCandidate shadowSquare{};
    shadowSquare.width = 1024;
    shadowSquare.height = 1024;
    shadowSquare.depthWriteDraws = 450;
    shadowSquare.hasDepthClear = true;
    shadowSquare.depthClearValue = 1.0f;
    shadowSquare.hasCompareOp = true;
    shadowSquare.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    shadowSquare.scratchRecorded = true;

    DepthPassCandidate uiNoDraws{};
    uiNoDraws.width = 1920;
    uiNoDraws.height = 1080;
    uiNoDraws.depthWriteDraws = 0;
    uiNoDraws.hasCompareOp = true;
    uiNoDraws.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    uiNoDraws.scratchRecorded = true;

    DepthPassCandidate atlasMismatch{};
    atlasMismatch.width = 2048;
    atlasMismatch.height = 512;
    atlasMismatch.depthWriteDraws = 300;
    atlasMismatch.hasDepthClear = true;
    atlasMismatch.depthClearValue = 0.0f;
    atlasMismatch.hasCompareOp = true;
    atlasMismatch.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    atlasMismatch.scratchRecorded = true;

    DepthPassCandidate endfieldMain{};
    endfieldMain.width = 1382;
    endfieldMain.height = 778;
    endfieldMain.depthWriteDraws = 180;
    endfieldMain.hasDepthClear = true;
    endfieldMain.depthClearValue = 0.0f;
    endfieldMain.hasCompareOp = true;
    endfieldMain.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    endfieldMain.scratchRecorded = true;

    const DepthPassCandidate cands[4] = {shadowSquare, uiNoDraws, atlasMismatch, endfieldMain};
    DepthPassSelectionResult sel{};
    const int best = selectPrimaryDepthCandidate(cands, 4, 1920, 1080, 0, &sel);
    EXPECT_EQ(best, 3);
    EXPECT_TRUE(sel.accepted);
    EXPECT_EQ(sel.convention, DepthConvention::Reversed);
    EXPECT_TRUE(sel.depthClearObserved);
}

TEST(DepthClassifierTest, HandlesStandardZAndPostRotationAspectMatch) {
    DepthPassCandidate c{};
    c.width = 778;
    c.height = 1382;
    c.depthWriteDraws = 90;
    c.hasDepthClear = true;
    c.depthClearValue = 1.0f;
    c.hasCompareOp = true;
    c.compareOp = VK_COMPARE_OP_LESS;

    const auto rotOk = classifyDepthCandidate(c, 1920, 1080, 90);
    EXPECT_TRUE(rotOk.accepted);
    EXPECT_EQ(rotOk.convention, DepthConvention::Standard);

    const auto rotBad = classifyDepthCandidate(c, 1920, 1080, 0);
    EXPECT_FALSE(rotBad.accepted);
}

}  // namespace
}  // namespace gfxstream::host::vk
