// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "gfxstream/common/logging.h"
#include "gfxstream/host/capture-v4-wire.h"
#include "gfxstream/host/capture_v4_bridge.h"
#include "vulkan_dispatch.h"

namespace gfxstream::host::vk {

namespace depth_classifier {

inline constexpr bool isDepthFormat(VkFormat fmt) noexcept {
    switch (fmt) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return true;
        default:
            return false;
    }
}

inline constexpr bool formatHasStencil(VkFormat fmt) noexcept {
    switch (fmt) {
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return true;
        default:
            return false;
    }
}

inline constexpr VkImageAspectFlags depthImageBarrierAspects(VkFormat fmt) noexcept {
    return VK_IMAGE_ASPECT_DEPTH_BIT |
           (formatHasStencil(fmt) ? VK_IMAGE_ASPECT_STENCIL_BIT : VkImageAspectFlags(0));
}

inline bool prepareTrackedDepthImageCreateInfo(VkImageCreateInfo& ci) noexcept {
    if (!isDepthFormat(ci.format) || ci.imageType != VK_IMAGE_TYPE_2D || ci.extent.width < 320 ||
        ci.extent.height < 180 || ci.samples != VK_SAMPLE_COUNT_1_BIT) {
        return false;
    }
    ci.usage &= ~VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    ci.usage |= VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return true;
}

inline constexpr VkMemoryPropertyFlags sanitizeDepthMemoryPropertyFlags(
    VkMemoryPropertyFlags flags) noexcept {
    return flags & ~VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
}

inline float postRotationAspectMismatch(uint32_t depthWidth, uint32_t depthHeight,
                                        uint32_t displayWidth, uint32_t displayHeight,
                                        uint32_t zRotDeg) noexcept {
    if (depthWidth == 0 || depthHeight == 0 || displayWidth == 0 || displayHeight == 0) {
        return 0.0f;
    }
    const bool rotSwap = (zRotDeg == 90 || zRotDeg == 270);
    const uint32_t effDepthW = rotSwap ? depthHeight : depthWidth;
    const uint32_t effDepthH = rotSwap ? depthWidth : depthHeight;
    const float depthAspect = static_cast<float>(effDepthW) / static_cast<float>(effDepthH);
    const float displayAspect = static_cast<float>(displayWidth) / static_cast<float>(displayHeight);
    const float denom = (depthAspect > displayAspect) ? depthAspect : displayAspect;
    if (denom <= 0.0f) return 1.0f;
    return std::fabs(depthAspect - displayAspect) / denom;
}

struct DepthPassCandidate {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depthWriteDraws = 0;
    uint32_t totalDraws = 0;
    bool hasDepthClear = false;
    float depthClearValue = 0.0f;
    bool hasCompareOp = false;
    VkCompareOp compareOp = VK_COMPARE_OP_ALWAYS;
    bool compareAmbiguous = false;
    uint32_t scratchSlot = 0;
    bool scratchRecorded = false;
    uint64_t depthImageGeneration = 0;
    uint64_t commandBufferGeneration = 0;
    uint64_t recordingGeneration = 0;
};

struct DepthPassSelectionResult {
    bool accepted = false;
    modavd::capture_v4::DepthConvention convention = modavd::capture_v4::DepthConvention::Unknown;
    bool depthClearObserved = false;
    float aspectMismatch = 0.0f;
    const char* rejectReason = "none";
};

inline DepthPassSelectionResult classifyDepthCandidate(const DepthPassCandidate& c,
                                                       uint32_t displayWidth,
                                                       uint32_t displayHeight,
                                                       uint32_t zRotDeg) noexcept {
    DepthPassSelectionResult res{};
    if (c.width < 320 || c.height < 180) {
        res.rejectReason = "too_small";
        return res;
    }
    if (c.depthWriteDraws == 0) {
        res.rejectReason = "no_depth_writes";
        return res;
    }
    if (c.width == c.height && c.width < 2048) {
        res.rejectReason = "shadow_map_square";
        return res;
    }
    if (displayWidth > 0 && displayHeight > 0) {
        res.aspectMismatch =
            postRotationAspectMismatch(c.width, c.height, displayWidth, displayHeight, zRotDeg);
        if (res.aspectMismatch > 0.35f) {
            res.rejectReason = "aspect_mismatch";
            return res;
        }
    }

    using DC = modavd::capture_v4::DepthConvention;
    const bool isLess = c.hasCompareOp && (c.compareOp == VK_COMPARE_OP_LESS ||
                                           c.compareOp == VK_COMPARE_OP_LESS_OR_EQUAL);
    const bool isGreater = c.hasCompareOp && (c.compareOp == VK_COMPARE_OP_GREATER ||
                                              c.compareOp == VK_COMPARE_OP_GREATER_OR_EQUAL);

    if (c.hasDepthClear && !c.compareAmbiguous) {
        if (c.depthClearValue == 0.0f && (isGreater || !c.hasCompareOp)) {
            res.convention = DC::Reversed;
            res.depthClearObserved = true;
            res.accepted = true;
            return res;
        }
        if (c.depthClearValue == 1.0f && (isLess || !c.hasCompareOp)) {
            res.convention = DC::Standard;
            res.depthClearObserved = true;
            res.accepted = true;
            return res;
        }
        res.rejectReason = "clear_compare_mismatch";
        return res;
    }

    if (c.compareAmbiguous || !c.hasCompareOp) {
        res.rejectReason = "ambiguous_compare_op";
        return res;
    }

    if (isGreater) {
        res.convention = DC::Reversed;
        res.depthClearObserved = false;
        res.accepted = true;
        return res;
    }
    if (isLess) {
        res.convention = DC::Standard;
        res.depthClearObserved = false;
        res.accepted = true;
        return res;
    }

    res.rejectReason = "unsupported_compare_op";
    return res;
}

inline int selectPrimaryDepthCandidate(const DepthPassCandidate* candidates, size_t count,
                                       uint32_t displayWidth, uint32_t displayHeight,
                                       uint32_t zRotDeg,
                                       DepthPassSelectionResult* outBestResult = nullptr) noexcept {
    int bestIndex = -1;
    DepthPassSelectionResult bestResult{};
    for (size_t i = 0; i < count; ++i) {
        const auto r =
            classifyDepthCandidate(candidates[i], displayWidth, displayHeight, zRotDeg);
        if (!r.accepted) continue;
        if (bestIndex < 0) {
            bestIndex = static_cast<int>(i);
            bestResult = r;
            continue;
        }
        const auto& cur = candidates[i];
        const auto& best = candidates[bestIndex];
        if (cur.depthWriteDraws != best.depthWriteDraws) {
            if (cur.depthWriteDraws > best.depthWriteDraws) {
                bestIndex = static_cast<int>(i);
                bestResult = r;
            }
            continue;
        }
        if (r.aspectMismatch + 0.005f < bestResult.aspectMismatch) {
            bestIndex = static_cast<int>(i);
            bestResult = r;
            continue;
        }
        if (bestResult.aspectMismatch + 0.005f < r.aspectMismatch) {
            continue;
        }
        const uint64_t curArea = static_cast<uint64_t>(cur.width) * cur.height;
        const uint64_t bestArea = static_cast<uint64_t>(best.width) * best.height;
        if (curArea > bestArea) {
            bestIndex = static_cast<int>(i);
            bestResult = r;
        }
    }
    if (outBestResult && bestIndex >= 0) {
        *outBestResult = bestResult;
    }
    return bestIndex;
}

}  // namespace depth_classifier

struct HostDepthAttachmentMeta {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkAttachmentLoadOp loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkAttachmentStoreOp storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkImageLayout initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout finalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
};

struct HostDepthSubpassMeta {
    uint32_t depthAttachment = VK_ATTACHMENT_UNUSED;
    VkImageLayout depthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
};

struct HostDepthPipelineState {
    bool valid = false;
    bool depthTestDynamic = false;
    bool depthWriteDynamic = false;
    bool depthCompareDynamic = false;
    VkBool32 depthTestEnable = VK_FALSE;
    VkBool32 depthWriteEnable = VK_FALSE;
    VkCompareOp depthCompareOp = VK_COMPARE_OP_ALWAYS;
};

struct HostActiveDepthPass {
    bool active = false;
    bool dynamic = false;
    bool isPrimaryCmd = false;
    VkImage depthImage = VK_NULL_HANDLE;
    VkImageView depthView = VK_NULL_HANDLE;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkImageLayout currentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout finalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t drawCalls = 0;
    uint32_t depthWriteDraws = 0;
    bool hasDepthClear = false;
    float depthClearValue = 0.0f;
    bool hasCompareOp = false;
    VkCompareOp compareOp = VK_COMPARE_OP_ALWAYS;
    bool compareAmbiguous = false;
    uint64_t depthImageGeneration = 0;
    uint64_t commandBufferGeneration = 0;
    uint64_t recordingGeneration = 0;
    uint32_t currentSubpass = 0;
    std::vector<HostDepthSubpassMeta> subpasses;
    std::vector<HostDepthAttachmentMeta> attachments;
    std::vector<VkImage> fbImages;
    std::vector<VkImageView> fbViews;
    std::vector<VkFormat> fbFormats;
};

#ifdef _WIN32

// Precompiled SPIR-V compute shader:
// layout(local_size_x = 8, local_size_y = 8) in;
// binding 0: sampler2D uDepthTex (VK_IMAGE_ASPECT_DEPTH_BIT view)
// binding 1: writeonly image2D uScratchDepth (r32f)
inline constexpr uint32_t kHostDepthExtractSpv[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x00000043, 0x00000000, 0x00020011, 0x00000001, 0x00020011,
    0x00000032, 0x0006000b, 0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e,
    0x00000000, 0x00000001, 0x0006000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d,
    0x00060010, 0x00000004, 0x00000011, 0x00000008, 0x00000008, 0x00000001, 0x00030003, 0x00000002,
    0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00030005, 0x00000009, 0x00000070,
    0x00080005, 0x0000000d, 0x475f6c67, 0x61626f6c, 0x766e496c, 0x7461636f, 0x496e6f69, 0x00000044,
    0x00040005, 0x00000012, 0x657a6973, 0x00000000, 0x00060005, 0x00000016, 0x72635375, 0x68637461,
    0x74706544, 0x00000068, 0x00030005, 0x0000002f, 0x00000064, 0x00050005, 0x00000033, 0x70654475,
    0x65546874, 0x00000078, 0x00040047, 0x0000000d, 0x0000000b, 0x0000001c, 0x00040047, 0x00000016,
    0x00000022, 0x00000000, 0x00040047, 0x00000016, 0x00000021, 0x00000001, 0x00030047, 0x00000016,
    0x00000019, 0x00040047, 0x00000033, 0x00000022, 0x00000000, 0x00040047, 0x00000033, 0x00000021,
    0x00000000, 0x00040047, 0x00000042, 0x0000000b, 0x00000019, 0x00020013, 0x00000002, 0x00030021,
    0x00000003, 0x00000002, 0x00040015, 0x00000006, 0x00000020, 0x00000001, 0x00040017, 0x00000007,
    0x00000006, 0x00000002, 0x00040020, 0x00000008, 0x00000007, 0x00000007, 0x00040015, 0x0000000a,
    0x00000020, 0x00000000, 0x00040017, 0x0000000b, 0x0000000a, 0x00000003, 0x00040020, 0x0000000c,
    0x00000001, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000001, 0x00040017, 0x0000000e,
    0x0000000a, 0x00000002, 0x00030016, 0x00000013, 0x00000020, 0x00090019, 0x00000014, 0x00000013,
    0x00000001, 0x00000000, 0x00000000, 0x00000000, 0x00000002, 0x00000003, 0x00040020, 0x00000015,
    0x00000000, 0x00000014, 0x0004003b, 0x00000015, 0x00000016, 0x00000000, 0x00020014, 0x00000019,
    0x0004002b, 0x0000000a, 0x0000001a, 0x00000000, 0x00040020, 0x0000001b, 0x00000007, 0x00000006,
    0x0004002b, 0x0000000a, 0x00000024, 0x00000001, 0x00040020, 0x0000002e, 0x00000007, 0x00000013,
    0x00090019, 0x00000030, 0x00000013, 0x00000001, 0x00000000, 0x00000000, 0x00000000, 0x00000001,
    0x00000000, 0x0003001b, 0x00000031, 0x00000030, 0x00040020, 0x00000032, 0x00000000, 0x00000031,
    0x0004003b, 0x00000032, 0x00000033, 0x00000000, 0x0004002b, 0x00000006, 0x00000036, 0x00000000,
    0x00040017, 0x00000038, 0x00000013, 0x00000004, 0x0004002b, 0x00000013, 0x0000003e, 0x00000000,
    0x0004002b, 0x00000013, 0x0000003f, 0x3f800000, 0x0004002b, 0x0000000a, 0x00000041, 0x00000008,
    0x0006002c, 0x0000000b, 0x00000042, 0x00000041, 0x00000041, 0x00000024, 0x00050036, 0x00000002,
    0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003b, 0x00000008, 0x00000009,
    0x00000007, 0x0004003b, 0x00000008, 0x00000012, 0x00000007, 0x0004003b, 0x0000002e, 0x0000002f,
    0x00000007, 0x0004003d, 0x0000000b, 0x0000000f, 0x0000000d, 0x0007004f, 0x0000000e, 0x00000010,
    0x0000000f, 0x0000000f, 0x00000000, 0x00000001, 0x0004007c, 0x00000007, 0x00000011, 0x00000010,
    0x0003003e, 0x00000009, 0x00000011, 0x0004003d, 0x00000014, 0x00000017, 0x00000016, 0x00040068,
    0x00000007, 0x00000018, 0x00000017, 0x0003003e, 0x00000012, 0x00000018, 0x00050041, 0x0000001b,
    0x0000001c, 0x00000009, 0x0000001a, 0x0004003d, 0x00000006, 0x0000001d, 0x0000001c, 0x00050041,
    0x0000001b, 0x0000001e, 0x00000012, 0x0000001a, 0x0004003d, 0x00000006, 0x0000001f, 0x0000001e,
    0x000500af, 0x00000019, 0x00000020, 0x0000001d, 0x0000001f, 0x000400a8, 0x00000019, 0x00000021,
    0x00000020, 0x000300f7, 0x00000023, 0x00000000, 0x000400fa, 0x00000021, 0x00000022, 0x00000023,
    0x000200f8, 0x00000022, 0x00050041, 0x0000001b, 0x00000025, 0x00000009, 0x00000024, 0x0004003d,
    0x00000006, 0x00000026, 0x00000025, 0x00050041, 0x0000001b, 0x00000027, 0x00000012, 0x00000024,
    0x0004003d, 0x00000006, 0x00000028, 0x00000027, 0x000500af, 0x00000019, 0x00000029, 0x00000026,
    0x00000028, 0x000200f9, 0x00000023, 0x000200f8, 0x00000023, 0x000700f5, 0x00000019, 0x0000002a,
    0x00000020, 0x00000005, 0x00000029, 0x00000022, 0x000300f7, 0x0000002c, 0x00000000, 0x000400fa,
    0x0000002a, 0x0000002b, 0x0000002c, 0x000200f8, 0x0000002b, 0x000100fd, 0x000200f8, 0x0000002c,
    0x0004003d, 0x00000031, 0x00000034, 0x00000033, 0x0004003d, 0x00000007, 0x00000035, 0x00000009,
    0x00040064, 0x00000030, 0x00000037, 0x00000034, 0x0007005f, 0x00000038, 0x00000039, 0x00000037,
    0x00000035, 0x00000002, 0x00000036, 0x00050051, 0x00000013, 0x0000003a, 0x00000039, 0x00000000,
    0x0003003e, 0x0000002f, 0x0000003a, 0x0004003d, 0x00000014, 0x0000003b, 0x00000016, 0x0004003d,
    0x00000007, 0x0000003c, 0x00000009, 0x0004003d, 0x00000013, 0x0000003d, 0x0000002f, 0x00070050,
    0x00000038, 0x00000040, 0x0000003d, 0x0000003e, 0x0000003e, 0x0000003f, 0x00040063, 0x0000003b,
    0x0000003c, 0x00000040, 0x000100fd, 0x00010038,
};

class HostDepthScratchDevice {
   public:
    static constexpr size_t kDescriptorRingSize = 256;

    HostDepthScratchDevice() noexcept = default;
    ~HostDepthScratchDevice() noexcept { destroy(); }

    HostDepthScratchDevice(const HostDepthScratchDevice&) = delete;
    HostDepthScratchDevice& operator=(const HostDepthScratchDevice&) = delete;

    void configure(VulkanDispatch* vk, VkPhysicalDevice physdev, VkDevice device, uint64_t luid,
                   bool win32InteropEnabled, const VkPhysicalDeviceMemoryProperties& memProps,
                   PFN_vkGetMemoryWin32HandleKHR getMemoryWin32Handle,
                   PFN_vkGetSemaphoreWin32HandleKHR getSemaphoreWin32Handle) noexcept {
        mVk = vk;
        mPhysdev = physdev;
        mDevice = device;
        mLuid = luid;
        mEnabled = (win32InteropEnabled && vk && device && luid != 0 && getMemoryWin32Handle &&
                    getSemaphoreWin32Handle);
        mMemProps = memProps;
        mGetMemoryWin32Handle = getMemoryWin32Handle;
        mGetSemaphoreWin32Handle = getSemaphoreWin32Handle;
    }

    bool enabled() const noexcept { return mEnabled; }
    uint64_t luid() const noexcept { return mLuid; }
    uint32_t scratchEpoch() const noexcept { return mScratchEpoch; }
    VkSemaphore semaphore() const noexcept { return mSemaphore; }
    uint64_t nextTimelineValue() noexcept { return ++mNextTimelineValue; }
    void* sharedSemaphoreHandle() const noexcept { return mSharedSemHandle; }
    void* sharedImageHandle(uint32_t slot) const noexcept {
        return mSharedImageHandles[slot & 1];
    }

    bool ensureScratch(uint32_t width, uint32_t height) noexcept {
        if (!mEnabled || width < 640 || height < 360 || width > 8192 || height > 8192) {
            return false;
        }
        if (mFailed) return false;
        if (mWidth == width && mHeight == height && mImages[0] != VK_NULL_HANDLE &&
            mImages[1] != VK_NULL_HANDLE && mSemaphore != VK_NULL_HANDLE &&
            mPipeline != VK_NULL_HANDLE) {
            return true;
        }
        return rebuild(width, height);
    }

    bool encodeExtract(VkCommandBuffer cmd, VkImage srcImage, VkImageView srcDepthView,
                       VkFormat srcFormat, VkImageLayout currentLayout,
                       VkImageLayout restoreLayout, uint32_t scratchSlot) noexcept {
        if (!mEnabled || !cmd || !srcImage || !srcDepthView || !mPipeline || !mSampler ||
            mDescriptorPool == VK_NULL_HANDLE) {
            return false;
        }
        const uint32_t slot = scratchSlot & 1u;
        if (!mViews[slot] || !mImages[slot]) return false;

        VkDescriptorSet ds = mDescriptorSets[mDescriptorCursor];
        mDescriptorCursor = (mDescriptorCursor + 1) % kDescriptorRingSize;

        VkDescriptorImageInfo srcInfo{};
        srcInfo.sampler = mSampler;
        srcInfo.imageView = srcDepthView;
        srcInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorImageInfo dstInfo{};
        dstInfo.imageView = mViews[slot];
        dstInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = ds;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &srcInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = ds;
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[1].pImageInfo = &dstInfo;

        mVk->vkUpdateDescriptorSets(mDevice, 2, writes, 0, nullptr);

        const VkImageAspectFlags barrierAspects =
            depth_classifier::depthImageBarrierAspects(srcFormat);
        const VkImageLayout srcOldLayout =
            (currentLayout == VK_IMAGE_LAYOUT_UNDEFINED)
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                : currentLayout;
        const VkImageLayout srcRestoreLayout =
            (restoreLayout == VK_IMAGE_LAYOUT_UNDEFINED ||
             restoreLayout == VK_IMAGE_LAYOUT_PREINITIALIZED)
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                : restoreLayout;

        VkImageMemoryBarrier pre[2]{};
        pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        pre[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        pre[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        pre[0].oldLayout = srcOldLayout;
        pre[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        pre[0].image = srcImage;
        pre[0].subresourceRange = {barrierAspects, 0, 1, 0, 1};

        pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        pre[1].srcAccessMask = 0;
        pre[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        pre[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        pre[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        pre[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        pre[1].image = mImages[slot];
        pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        mVk->vkCmdPipelineBarrier(cmd,
                                  VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT |
                                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                                  2, pre);

        mVk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline);
        mVk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipelineLayout, 0, 1,
                                     &ds, 0, nullptr);
        mVk->vkCmdDispatch(cmd, (mWidth + 7) / 8, (mHeight + 7) / 8, 1);

        VkImageMemoryBarrier post[2]{};
        post[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        post[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        post[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        post[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        post[0].newLayout = srcRestoreLayout;
        post[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        post[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        post[0].image = srcImage;
        post[0].subresourceRange = {barrierAspects, 0, 1, 0, 1};

        post[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        post[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        post[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;
        post[1].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        post[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        post[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        post[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        post[1].image = mImages[slot];
        post[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        mVk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                  VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2,
                                  post);
        return true;
    }

    uint32_t allocateScratchSlot() noexcept {
        const uint32_t slot = mScratchFlip & 1u;
        mScratchFlip ^= 1u;
        return slot;
    }

    void destroy() noexcept {
        if (!mVk || !mDevice) return;
        if (mScratchEpoch != 0) {
            capture_v4_bridge::invalidateDepthScratchEpoch(mScratchEpoch);
        }
        destroyScratchImagesLocked();
        for (auto& old : mRetiredScratch) {
            for (size_t i = 0; i < 2; ++i) {
                if (old.views[i]) mVk->vkDestroyImageView(mDevice, old.views[i], nullptr);
                if (old.images[i]) mVk->vkDestroyImage(mDevice, old.images[i], nullptr);
                if (old.memories[i]) mVk->vkFreeMemory(mDevice, old.memories[i], nullptr);
                if (old.sharedHandles[i]) CloseHandle(static_cast<HANDLE>(old.sharedHandles[i]));
            }
        }
        mRetiredScratch.clear();
        if (mSampler) {
            mVk->vkDestroySampler(mDevice, mSampler, nullptr);
            mSampler = VK_NULL_HANDLE;
        }
        if (mDescriptorPool) {
            mVk->vkDestroyDescriptorPool(mDevice, mDescriptorPool, nullptr);
            mDescriptorPool = VK_NULL_HANDLE;
        }
        if (mPipeline) {
            mVk->vkDestroyPipeline(mDevice, mPipeline, nullptr);
            mPipeline = VK_NULL_HANDLE;
        }
        if (mPipelineLayout) {
            mVk->vkDestroyPipelineLayout(mDevice, mPipelineLayout, nullptr);
            mPipelineLayout = VK_NULL_HANDLE;
        }
        if (mSetLayout) {
            mVk->vkDestroyDescriptorSetLayout(mDevice, mSetLayout, nullptr);
            mSetLayout = VK_NULL_HANDLE;
        }
        if (mSemaphore) {
            mVk->vkDestroySemaphore(mDevice, mSemaphore, nullptr);
            mSemaphore = VK_NULL_HANDLE;
        }
        if (mSharedSemHandle) {
            CloseHandle(static_cast<HANDLE>(mSharedSemHandle));
            mSharedSemHandle = nullptr;
        }
        mDescriptorSets.fill(VK_NULL_HANDLE);
    }

   private:
    std::optional<uint32_t> findDeviceLocalMemoryType(uint32_t bits) const noexcept {
        for (uint32_t i = 0; i < mMemProps.memoryTypeCount; ++i) {
            const auto flags = mMemProps.memoryTypes[i].propertyFlags;
            if ((bits & (1u << i)) && (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
                !(flags & (VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
                           VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))) {
                return i;
            }
        }
        for (uint32_t i = 0; i < mMemProps.memoryTypeCount; ++i) {
            const auto flags = mMemProps.memoryTypes[i].propertyFlags;
            if ((bits & (1u << i)) && (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
                !(flags & VK_MEMORY_PROPERTY_PROTECTED_BIT)) {
                return i;
            }
        }
        return std::nullopt;
    }

    struct RetiredScratchEpoch {
        VkImageView views[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkImage images[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkDeviceMemory memories[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        void* sharedHandles[2] = {nullptr, nullptr};
    };
    std::vector<RetiredScratchEpoch> mRetiredScratch;

    void retireCurrentScratchLocked() noexcept {
        if (!mImages[0] && !mImages[1]) return;
        RetiredScratchEpoch r{};
        for (size_t i = 0; i < 2; ++i) {
            r.views[i] = mViews[i];
            r.images[i] = mImages[i];
            r.memories[i] = mMemories[i];
            r.sharedHandles[i] = mSharedImageHandles[i];
            mViews[i] = VK_NULL_HANDLE;
            mImages[i] = VK_NULL_HANDLE;
            mMemories[i] = VK_NULL_HANDLE;
            mSharedImageHandles[i] = nullptr;
        }
        mRetiredScratch.push_back(r);
        if (mRetiredScratch.size() > 6) {
            auto old = mRetiredScratch.front();
            mRetiredScratch.erase(mRetiredScratch.begin());
            for (size_t i = 0; i < 2; ++i) {
                if (old.views[i]) mVk->vkDestroyImageView(mDevice, old.views[i], nullptr);
                if (old.images[i]) mVk->vkDestroyImage(mDevice, old.images[i], nullptr);
                if (old.memories[i]) mVk->vkFreeMemory(mDevice, old.memories[i], nullptr);
                if (old.sharedHandles[i]) CloseHandle(static_cast<HANDLE>(old.sharedHandles[i]));
            }
        }
    }

    void destroyScratchImagesLocked() noexcept {
        for (size_t i = 0; i < 2; ++i) {
            if (mViews[i]) {
                mVk->vkDestroyImageView(mDevice, mViews[i], nullptr);
                mViews[i] = VK_NULL_HANDLE;
            }
            if (mImages[i]) {
                mVk->vkDestroyImage(mDevice, mImages[i], nullptr);
                mImages[i] = VK_NULL_HANDLE;
            }
            if (mMemories[i]) {
                mVk->vkFreeMemory(mDevice, mMemories[i], nullptr);
                mMemories[i] = VK_NULL_HANDLE;
            }
            if (mSharedImageHandles[i]) {
                CloseHandle(static_cast<HANDLE>(mSharedImageHandles[i]));
                mSharedImageHandles[i] = nullptr;
            }
        }
        mWidth = 0;
        mHeight = 0;
    }

    bool initPipelineAndSemaphore() noexcept {
        if (mSemaphore == VK_NULL_HANDLE) {
            VkExportSemaphoreCreateInfo exportSem{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
            exportSem.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;

            VkSemaphoreTypeCreateInfo semType{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
            semType.pNext = &exportSem;
            semType.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            semType.initialValue = 0;

            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            sci.pNext = &semType;
            if (mVk->vkCreateSemaphore(mDevice, &sci, nullptr, &mSemaphore) != VK_SUCCESS) {
                return false;
            }

            VkSemaphoreGetWin32HandleInfoKHR ghi{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR};
            ghi.semaphore = mSemaphore;
            ghi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
            HANDLE semH = nullptr;
            if (mGetSemaphoreWin32Handle(mDevice, &ghi, &semH) != VK_SUCCESS || !semH) {
                return false;
            }
            mSharedSemHandle = semH;
        }

        if (mPipeline != VK_NULL_HANDLE) return true;

        VkSamplerCreateInfo sampCi{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampCi.magFilter = VK_FILTER_NEAREST;
        sampCi.minFilter = VK_FILTER_NEAREST;
        sampCi.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampCi.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampCi.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampCi.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (mVk->vkCreateSampler(mDevice, &sampCi, nullptr, &mSampler) != VK_SUCCESS) {
            return false;
        }

        const VkDescriptorSetLayoutBinding bindings[2] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dlci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dlci.bindingCount = 2;
        dlci.pBindings = bindings;
        if (mVk->vkCreateDescriptorSetLayout(mDevice, &dlci, nullptr, &mSetLayout) != VK_SUCCESS) {
            return false;
        }

        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &mSetLayout;
        if (mVk->vkCreatePipelineLayout(mDevice, &plci, nullptr, &mPipelineLayout) != VK_SUCCESS) {
            return false;
        }

        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = sizeof(kHostDepthExtractSpv);
        smci.pCode = kHostDepthExtractSpv;
        VkShaderModule shader = VK_NULL_HANDLE;
        if (mVk->vkCreateShaderModule(mDevice, &smci, nullptr, &shader) != VK_SUCCESS) {
            return false;
        }

        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = shader;
        cpci.stage.pName = "main";
        cpci.layout = mPipelineLayout;
        cpci.basePipelineIndex = -1;
        const VkResult pipeRes =
            mVk->vkCreateComputePipelines(mDevice, VK_NULL_HANDLE, 1, &cpci, nullptr, &mPipeline);
        mVk->vkDestroyShaderModule(mDevice, shader, nullptr);
        if (pipeRes != VK_SUCCESS) {
            return false;
        }

        const VkDescriptorPoolSize poolSizes[2] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kDescriptorRingSize},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kDescriptorRingSize},
        };
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = kDescriptorRingSize;
        dpci.poolSizeCount = 2;
        dpci.pPoolSizes = poolSizes;
        if (mVk->vkCreateDescriptorPool(mDevice, &dpci, nullptr, &mDescriptorPool) != VK_SUCCESS) {
            return false;
        }

        std::array<VkDescriptorSetLayout, kDescriptorRingSize> layouts{};
        layouts.fill(mSetLayout);
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = mDescriptorPool;
        dsai.descriptorSetCount = kDescriptorRingSize;
        dsai.pSetLayouts = layouts.data();
        if (mVk->vkAllocateDescriptorSets(mDevice, &dsai, mDescriptorSets.data()) != VK_SUCCESS) {
            return false;
        }
        return true;
    }

    bool rebuild(uint32_t width, uint32_t height) noexcept {
        if (!initPipelineAndSemaphore()) {
            mFailed = true;
            destroy();
            return false;
        }
        if (mScratchEpoch != 0) {
            capture_v4_bridge::invalidateDepthScratchEpoch(mScratchEpoch);
            if (mVk->vkDeviceWaitIdle) {
                mVk->vkDeviceWaitIdle(mDevice);
            }
            // Defer destroying previous scratch VkImages/VkDeviceMemory so any
            // in-flight cross-device/command-buffer references remain valid.
            retireCurrentScratchLocked();
        } else {
            destroyScratchImagesLocked();
        }

        for (size_t i = 0; i < 2; ++i) {
            VkExternalMemoryImageCreateInfo extImg{
                VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
            extImg.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

            VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ici.pNext = &extImg;
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = VK_FORMAT_R32_SFLOAT;
            ici.extent = {width, height, 1};
            ici.mipLevels = 1;
            ici.arrayLayers = 1;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (mVk->vkCreateImage(mDevice, &ici, nullptr, &mImages[i]) != VK_SUCCESS) {
                mFailed = true;
                destroyScratchImagesLocked();
                return false;
            }

            VkMemoryRequirements req{};
            mVk->vkGetImageMemoryRequirements(mDevice, mImages[i], &req);
            const auto memIdx = findDeviceLocalMemoryType(req.memoryTypeBits);
            if (!memIdx) {
                mFailed = true;
                destroyScratchImagesLocked();
                return false;
            }

            VkMemoryDedicatedAllocateInfo dedicated{
                VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
            dedicated.image = mImages[i];

            VkExportMemoryAllocateInfo exportMem{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
            exportMem.pNext = &dedicated;
            exportMem.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.pNext = &exportMem;
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = *memIdx;
            if (mVk->vkAllocateMemory(mDevice, &mai, nullptr, &mMemories[i]) != VK_SUCCESS ||
                mVk->vkBindImageMemory(mDevice, mImages[i], mMemories[i], 0) != VK_SUCCESS) {
                mFailed = true;
                destroyScratchImagesLocked();
                return false;
            }

            VkMemoryGetWin32HandleInfoKHR mghi{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
            mghi.memory = mMemories[i];
            mghi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
            HANDLE imgH = nullptr;
            if (mGetMemoryWin32Handle(mDevice, &mghi, &imgH) != VK_SUCCESS || !imgH) {
                mFailed = true;
                destroyScratchImagesLocked();
                return false;
            }
            mSharedImageHandles[i] = imgH;

            VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            ivci.image = mImages[i];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = VK_FORMAT_R32_SFLOAT;
            ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (mVk->vkCreateImageView(mDevice, &ivci, nullptr, &mViews[i]) != VK_SUCCESS) {
                mFailed = true;
                destroyScratchImagesLocked();
                return false;
            }
        }

        static std::atomic<uint32_t> sNextEpoch{1};
        mScratchEpoch = sNextEpoch.fetch_add(1, std::memory_order_relaxed);
        mWidth = width;
        mHeight = height;
        return true;
    }

    VulkanDispatch* mVk = nullptr;
    VkPhysicalDevice mPhysdev = VK_NULL_HANDLE;
    VkDevice mDevice = VK_NULL_HANDLE;
    uint64_t mLuid = 0;
    bool mEnabled = false;
    bool mFailed = false;
    VkPhysicalDeviceMemoryProperties mMemProps{};
    PFN_vkGetMemoryWin32HandleKHR mGetMemoryWin32Handle = nullptr;
    PFN_vkGetSemaphoreWin32HandleKHR mGetSemaphoreWin32Handle = nullptr;

    uint32_t mWidth = 0;
    uint32_t mHeight = 0;
    uint32_t mScratchEpoch = 0;
    uint32_t mScratchFlip = 0;
    uint64_t mNextTimelineValue = 0;

    VkSemaphore mSemaphore = VK_NULL_HANDLE;
    void* mSharedSemHandle = nullptr;

    VkImage mImages[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDeviceMemory mMemories[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkImageView mViews[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    void* mSharedImageHandles[2] = {nullptr, nullptr};

    VkSampler mSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout mSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPipelineLayout = VK_NULL_HANDLE;
    VkPipeline mPipeline = VK_NULL_HANDLE;
    VkDescriptorPool mDescriptorPool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kDescriptorRingSize> mDescriptorSets{};
    size_t mDescriptorCursor = 0;
};

#endif  // _WIN32

}  // namespace gfxstream::host::vk
