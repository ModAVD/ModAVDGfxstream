// Copyright 2023 The Android Open Source Project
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

#include <cstdint>
#include <memory>
#include <unordered_map>

#include "emulated_textures/astc_bc3_policy.h"
#include "goldfish_vk_dispatch.h"
#include "vulkan/vulkan.h"

namespace gfxstream {
namespace host {
namespace vk {

struct ShaderData {
    const uint32_t* code;  // Pointer to shader's compiled spir-v code
    const size_t size;     // size of the code in bytes
};

enum class AstcDecoder { Old, NewRgb, NewBc3, NewBc7 };
// The decoders that write BC blocks: 2D only, and they need the size of the mip level.
inline bool writesBcBlocks(AstcDecoder decoder) {
    return decoder == AstcDecoder::NewBc3 || decoder == AstcDecoder::NewBc7;
}
const char* string_AstcDecoder(AstcDecoder);

// Holds the Vulkan resources for the GPU decompression pipeline of a given emulated texture format.
// GpuDecompressionPipeline should be reused, use GpuDecompressionPipelineManager for that.
class GpuDecompressionPipeline {
   public:
    // Factory method. Returns null if pipeline initialization failed.
    static std::unique_ptr<GpuDecompressionPipeline> create(
        VulkanDispatch* vk, VkDevice device, VkFormat compressedFormat,
        VkImageType imageType, AstcDecoder astcDecoder, VkDescriptorSetLayout descriptorSetLayout,
        VkPipelineLayout pipelineLayout);

    // GpuDecompressionPipeline is neither copyable nor movable.
    // This allows us to safely release Vulkan resources in the destructor
    GpuDecompressionPipeline(const GpuDecompressionPipeline&) = delete;
    GpuDecompressionPipeline& operator=(const GpuDecompressionPipeline&) = delete;

    // Destructor, will release any Vulkan resource we hold
    ~GpuDecompressionPipeline();

    // Accessors
    VkPipeline pipeline() const { return mPipeline; }
    VkPipelineLayout pipelineLayout() const { return mPipelineLayout; }
    VkDescriptorSetLayout descriptorSetLayout() const { return mDescriptorSetLayout; }

   private:
    GpuDecompressionPipeline(VulkanDispatch* vk, VkDevice device,
                             VkFormat compressedFormat, VkImageType imageType,
                             AstcDecoder astcDecoder, VkDescriptorSetLayout descriptorSetLayout,
                             VkPipelineLayout pipelineLayout);

    // Initializes the compute shader pipeline
    bool initialize();

    // Member variables set in the constructor
    VulkanDispatch* mVk;
    VkDevice mDevice;
    VkFormat mCompressedFormat;
    VkImageType mImageType;
    AstcDecoder mAstcDecoder;  // Only used for ASTC formats
    VkDescriptorSetLayout mDescriptorSetLayout;
    VkPipelineLayout mPipelineLayout;

    // Member variables set by initialize()
    VkPipeline mPipeline = VK_NULL_HANDLE;
};

// Acts as a cache for GpuDecompressionPipeline objects
// Currently no eviction strategy, but the maximum number of entries is bounded by the number of
// compressed formats that we emulate.
// Thread-safety: not thread safe. Access to members of this class must be synchronized externally.
class GpuDecompressionPipelineManager {
   public:
    // TODO(gregschlom) remove this once we fully remove the old decoder
    static void setAstcDecoder(AstcDecoder value);

    // MAS local (ModAVD/ModAVD#254): set once at startup from ANDROID_EMU_VK_ASTC_BC3.
    static void setAstcBc3Mode(AstcBc3Mode mode, const VkImageFormatProperties& limits);
    static AstcBc3Mode astcBc3Mode();
    AstcBc3Decision astcBc3Decision(const VkImageCreateInfo& createInfo) const;

    // The decoder of an ASTC image: NewBc3 or NewBc7 if decideAstcBc3() said so for it, the default
    // decoder (setAstcDecoder) otherwise. Chosen once per image; see CompressedImageInfo.
    static AstcDecoder astcDecoderFor(const AstcBc3Decision& decision);

    // MAS local (ModAVD/ModAVD#254): builds the 2D pipeline that `mode` uses (AstcToBc3 or
    // AstcToBc7) once on `device` and destroys it again. False if the driver does not build it: the
    // host check (astcBc3MissingHostSupport) only looks at what the driver reports, and a BC image
    // whose pipeline fails is never decoded. Called once at startup, before any BC image.
    static bool astcBc3PipelineBuilds(VulkanDispatch* vk, VkDevice device, AstcBc3Mode mode);

    GpuDecompressionPipelineManager(VulkanDispatch* vk, VkDevice device);

    // Returns the cached pipeline for the decompression of a given image format and type.
    // `astcDecoder` picks the shader for ASTC formats and is ignored for the other formats.
    // If the pipeline doesn't exist yet, it will be created and initialized.
    // Returns null if initialization of the pipeline failed.
    GpuDecompressionPipeline* get(VkFormat compressedFormat, VkImageType imageType,
                                  AstcDecoder astcDecoder);

    // Erases everything from the cache
    void clear();

    ~GpuDecompressionPipelineManager();

    // GpuDecompressionPipelineManager is neither copyable nor movable.
    // This allows us to safely release Vulkan resources in the destructor
    GpuDecompressionPipelineManager(const GpuDecompressionPipelineManager&) = delete;
    GpuDecompressionPipelineManager& operator=(const GpuDecompressionPipelineManager&) = delete;

   private:
    struct PipelineKey {
        VkFormat format;
        VkImageType imageType;
        AstcDecoder astcDecoder;

        bool operator==(const PipelineKey& other) const {
            return format == other.format && imageType == other.imageType &&
                   astcDecoder == other.astcDecoder;
        }
    };

    struct PipelineKeyHash {
        size_t operator()(const PipelineKey& key) const {
            size_t h = static_cast<size_t>(key.format);
            h = h * 31 + static_cast<size_t>(key.imageType);
            h = h * 31 + static_cast<size_t>(key.astcDecoder);
            return h;
        }
    };

    VkDescriptorSetLayout getDescriptorSetLayout();
    VkPipelineLayout getPipelineLayout();

    std::unordered_map<PipelineKey, std::unique_ptr<GpuDecompressionPipeline>, PipelineKeyHash>
        mPipelines;

    VulkanDispatch* mVk = nullptr;
    VkDevice mDevice = VK_NULL_HANDLE;
    VkDescriptorSetLayout mDescriptorSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPipelineLayout = VK_NULL_HANDLE;
};

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
