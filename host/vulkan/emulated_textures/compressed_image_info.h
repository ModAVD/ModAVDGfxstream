// Copyright 2022 The Android Open Source Project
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

#include <vulkan/vulkan.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "emulated_textures/astc_bc3_stats.h"
#include "emulated_textures/astc_texture.h"
#include "emulated_textures/gpu_decompression_pipeline.h"
#include "goldfish_vk_dispatch.h"

namespace gfxstream {
namespace host {
namespace vk {

class CompressedImageInfo {
   public:
    // Static methods

    // Returns the format that an image (or a view) of `compFmt` is converted to, if the original
    // format isn't natively supported by the GPU. `astcOutput` says whether an ASTC image is
    // transcoded to BC3 or BC7 (MAS, see astc_bc3_policy.h); it is ignored for ETC2 / EAC. For a
    // view on an existing image use getOutputFormatForView(), which uses that image's decision.
    static VkFormat getOutputFormat(VkFormat compFmt, AstcOutput astcOutput);

    // The same, where there is no image to ask: format queries and render pass attachments.
    // Use the ordinary decoded format; queries may also intersect the opt-in BC paths.
    static VkFormat getOutputFormatWithoutImage(VkFormat compFmt);

    // With ANDROID_EMU_VK_ASTC_BC3=2 or 3 an image of an ASTC format is stored as BC3 / BC7 or as
    // RGBA8 depending on the image, so format queries have to report only what both support.
    // Returns the other format to intersect with (the BC one), or VK_FORMAT_UNDEFINED when
    // getOutputFormatWithoutImage() is the only possible output format.
    static VkFormat getOtherOutputFormatWithoutImage(VkFormat compFmt);

    // Returns the image format used to store the compressed data. Each pixel in the compressed
    // mipmaps will hold an entire compressed block.
    static VkFormat getCompressedMipmapsFormat(VkFormat compFmt);

    static bool needEmulatedAlpha(VkFormat format);

    // Returns a VkImageCopy to copy to/from the compressed data
    static VkImageCopy getCompressedMipmapsImageCopy(const VkImageCopy& origRegion,
                                                     const CompressedImageInfo* srcImg,
                                                     const CompressedImageInfo* dstImg);
    static VkImageCopy2 getCompressedMipmapsImageCopy(const VkImageCopy2& origRegion,
                                                      const CompressedImageInfo* srcImg,
                                                      const CompressedImageInfo* dstImg);


    // Constructors

    // TODO(gregschlom) Delete these constructors once we switch to holding a
    //  std::unique_ptr<CompressedImageInfo>
    CompressedImageInfo() = default;
    explicit CompressedImageInfo(VkDevice device);

    CompressedImageInfo(VkDevice device, const VkImageCreateInfo& createInfo,
                        GpuDecompressionPipelineManager* pipelineManager);

    // Public methods

    // Returns the VkImageCreateInfo needed to create the output image
    VkImageCreateInfo getOutputCreateInfo(const VkImageCreateInfo& createInfo) const;

    // Creates the compressed mipmap images, that is the VkImages holding the compressed data
    VkResult createCompressedMipmapImages(VulkanDispatch* vk, const VkImageCreateInfo& createInfo);

    // MAS local (ModAVD/ModAVD#254): counts this image in the ASTC / BC3 statistics until it is
    // destroyed, and logs the first image of each (format, type, reason). Call once, for an image
    // the guest created (not for the temporary one of a memory requirements query), after
    // createCompressedMipmapImages().
    void countInAstcBc3Stats(VulkanDispatch* vk);

    // Initializes the resources needed to perform CPU decompression of ASTC textures
    void initAstcCpuDecompression(VulkanDispatch* vk, VkPhysicalDevice physicalDevice);

    // Should be called when the guest calls vkCmdPipelineBarrier.
    // This function checks if the image barrier transitions the compressed image to a layout where
    // it will be read from, and if so, it decompresses the image.
    //
    // outputBarriers: any barrier that needs to be passed to the vkCmdPipelineBarrier call will be
    // added to this vector.
    // Returns whether image decompression happened.
    // Note: the global lock must be held when calling this method, because we call into
    // GpuDecompressionPipelineManager.
    bool willDecompress(const VkImageMemoryBarrier& targetBarrier) const;

    bool decompressIfNeeded(VulkanDispatch* vk, VkCommandBuffer commandBuffer,
                            VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                            const VkImageMemoryBarrier& targetBarrier,
                            std::vector<VkImageMemoryBarrier>& outputBarriers);

    void decompressOnCpu(VkCommandBuffer commandBuffer, uint8_t* srcAstcData, size_t astcDataSize,
                         VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount,
                         const VkBufferImageCopy* pRegions, const VkDecoderContext& context);

    void decompressOnCpu(VkCommandBuffer commandBuffer, uint8_t* srcAstcData, size_t astcDataSize,
                         const VkCopyBufferToImageInfo2* pCopyBufferToImageInfo, const VkDecoderContext& context);

    VkMemoryRequirements getMemoryRequirements() const;

    VkResult bindCompressedMipmapsMemory(VulkanDispatch* vk, VkDeviceMemory memory,
                                         VkDeviceSize memoryOffset);

    // Given a VkBufferImageCopy object for the original image, returns a new
    // VkBufferImageCopy that points to the same location in the compressed mipmap images.
    VkBufferImageCopy getBufferImageCopy(const VkBufferImageCopy& origRegion) const;
    VkBufferImageCopy2 getBufferImageCopy(const VkBufferImageCopy2& origRegion) const;
    VkMemoryToImageCopy getMemoryToImageCopy(const VkMemoryToImageCopy& origRegion) const;
    VkImageToMemoryCopy getImageToMemoryCopy(const VkImageToMemoryCopy& origRegion) const;
    std::vector<VkHostImageLayoutTransitionInfo> getImageLayoutTransitions(
        const VkHostImageLayoutTransitionInfo& srcTransition);

    // Releases all the resources used by this class. It may no longer be used after calling this.
    void destroy(VulkanDispatch* vk);

    // Accessors

    bool isEtc2() const;
    bool isAstc() const;
    VkDevice device() const { return mDevice; }
    // The original compressed format of the image, as created by the guest.
    VkFormat compressedFormat() const { return mCompressedFormat; }
    VkImage compressedMipmap(uint32_t level) const {
        if (level >= mCompressedMipmaps.size()) {
            return VK_NULL_HANDLE;
        }
        return mCompressedMipmaps[level];
    }
    VkImage outputImage() { return mOutputImage; }
    // The format of a view on the output image, for a view of `viewFormat` on the emulated image:
    // follows this image's decision, since the output image holds one format for all its views.
    VkFormat getOutputFormatForView(VkFormat viewFormat) const {
        return getOutputFormat(viewFormat, mAstcBc3.output);
    }
    const AstcBc3Decision& astcBc3Decision() const { return mAstcBc3; }
    // The usage that the guest asked for. The output image has more, see getOutputCreateInfo().
    VkImageUsageFlags guestUsage() const { return mGuestUsage; }
    void setOutputImage(VkImage image) { mOutputImage = image; }
    bool canDecompressOnCpu() { return mAstcTexture != nullptr; }
    bool successfullyDecompressedOnCpu() const {
        return mAstcTexture && mAstcTexture->successfullyDecompressed();
    }

   private:
    struct SubresourceViewKey {
        uint32_t mipLevel;
        uint32_t baseLayer;
        uint32_t layerCount;

        bool operator==(const SubresourceViewKey& other) const {
            return mipLevel == other.mipLevel && baseLayer == other.baseLayer &&
                   layerCount == other.layerCount;
        }
    };

    struct SubresourceViewKeyHash {
        size_t operator()(const SubresourceViewKey& key) const {
            size_t h = key.mipLevel;
            h = h * 31 + key.baseLayer;
            h = h * 31 + key.layerCount;
            return h;
        }
    };

    // Returns a vector of image barriers for the compressed mipmap images and the decompressed
    // image.
    std::vector<VkImageMemoryBarrier> getImageBarriers(const VkImageMemoryBarrier& srcBarrier);

    VkImageSubresourceRange getImageSubresourceRange(const VkImageSubresourceRange& range) const;

    // Initializes the compute shader pipeline to decompress the image.
    // No-op if this was already called successfully.
    VkResult initializeDecompressionPipeline(VulkanDispatch* vk, VkDevice device);

    VkDescriptorSet getDecompDescriptorSet(VulkanDispatch* vk, uint32_t mipLevel,
                                           uint32_t baseLayer, uint32_t layerCount);

    // Runs the decompression shader
    void decompress(VulkanDispatch* vk, VkCommandBuffer commandBuffer,
                    const VkImageSubresourceRange& range);

    // Returns the size of the image at a given mip level
    VkExtent3D mipmapExtent(uint32_t level) const;
    // Returns the size of the compressed mipmaps at a given mip level. This is mipmapExtent divided
    // by the block size, and rounded up.
    VkExtent3D compressedMipmapExtent(uint32_t level) const;
    // Returns an extent into the compressed mipmaps. This divides the components of origExtent by
    // the block size, and the result is clamped to not exceed the compressed mipmap size.
    VkExtent3D compressedMipmapPortion(const VkExtent3D& origExtent, uint32_t level) const;

    // Member variables

    // The original compressed format of this image. E.g.: VK_FORMAT_ASTC_4x4_UNORM_BLOCK
    VkFormat mCompressedFormat = VK_FORMAT_UNDEFINED;
    // MAS local (ModAVD/ModAVD#254): whether this (ASTC) image is transcoded to BC3 / BC7, decided
    // once from its create info, and the decoder that follows from it. The output format, the
    // shader and the dispatch are derived from these, so they are declared before mOutputFormat.
    AstcBc3Decision mAstcBc3;
    AstcDecoder mAstcDecoder = AstcDecoder::NewRgb;
    AstcBc3StatsEntry mAstcBc3Stats;
    // The guest's usage and flags.
    VkImageUsageFlags mGuestUsage = 0;
    VkImageCreateFlags mGuestFlags = 0;
    // The format that we decompressed the image to. E.g.: VK_FORMAT_R8G8B8A8_UINT
    VkFormat mOutputFormat = VK_FORMAT_UNDEFINED;
    // The format that we use to store the compressed data, since the original compressed format
    // isn't available. This holds one compressed block per pixel. E.g.: VK_FORMAT_R32G32B32A32_UINT
    VkFormat mCompressedMipmapsFormat = VK_FORMAT_UNDEFINED;

    VkImageType mImageType = VK_IMAGE_TYPE_MAX_ENUM;
    uint32_t mMipLevels = 1;     // Number of mip levels in the image
    VkExtent3D mExtent = {};     // Size of the image
    VkExtent2D mBlock = {1, 1};  // Size of the compressed blocks
    uint32_t mLayerCount = 1;

    VkDevice mDevice = VK_NULL_HANDLE;
    VkImage mOutputImage = VK_NULL_HANDLE;

    // Compressed data. Each mip level of the original image is stored as a separate VkImage, and
    // each pixel in those images contains an entire compressed block.
    std::vector<VkImage> mCompressedMipmaps;

    // The memory offset that we will use for each compressed mipmap.
    std::vector<VkDeviceSize> mMipmapOffsets;

    VkMemoryRequirements mMemoryRequirements;

    // Used to perform CPU decompression of ASTC textures. Null for non-ASTC images.
    std::unique_ptr<AstcTexture> mAstcTexture = nullptr;

    // Vulkan resources used by the decompression pipeline
    GpuDecompressionPipelineManager* mPipelineManager = nullptr;
    GpuDecompressionPipeline* mDecompPipeline = nullptr;
    std::vector<VkDescriptorSet> mDecompDescriptorSets;
    std::unordered_map<SubresourceViewKey, VkDescriptorSet, SubresourceViewKeyHash>
        mSubresourceDecompDescriptorSets;
    std::vector<VkDescriptorPool> mDecompDescriptorPools;
    std::vector<VkImageView> mCompressedMipmapsImageViews;
    std::vector<VkImageView> mOutputImageViews;
    bool mDecompPipelineInitialized = false;

};

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
