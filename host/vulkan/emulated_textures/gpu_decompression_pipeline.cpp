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

#include "gpu_decompression_pipeline.h"

#include <vulkan/vk_enum_string_helper.h>

#include "emulated_textures/shaders/decompression_shaders.h"
#include "gfxstream/common/logging.h"
#include "vk_format_utils.h"

namespace gfxstream {
namespace host {
namespace vk {
namespace {

// Which GPU decoder we use for ASTC textures.
// Note: we currently only enable ASTC decompression for native vulkan apps, and we try CPU
// decompression first, before falling back to GPU decompression.
static AstcDecoder activeAstcDecoder = AstcDecoder::NewRgb;

// MAS local (ModAVD/ModAVD#254): which ASTC images are transcoded to BC3 or BC7 instead.
static AstcBc3Mode activeAstcBc3Mode = AstcBc3Mode::Off;
static VkImageFormatProperties activeAstcBc3Limits = {};

struct ShaderGroup {
    ShaderData shader1D;
    ShaderData shader2D;
    ShaderData shader3D;
};

// Helper macro to declare the shader goups
#define DECLARE_SHADER_GROUP(Format)                                      \
    constexpr ShaderGroup kShader##Format {                               \
        .shader1D = {.code = decompression_shaders::Format##_1D,          \
                     .size = sizeof(decompression_shaders::Format##_1D)}, \
        .shader2D = {.code = decompression_shaders::Format##_2D,          \
                     .size = sizeof(decompression_shaders::Format##_2D)}, \
        .shader3D = {.code = decompression_shaders::Format##_3D,          \
                     .size = sizeof(decompression_shaders::Format##_3D)}, \
    }

DECLARE_SHADER_GROUP(Astc);
DECLARE_SHADER_GROUP(AstcToRgb);
DECLARE_SHADER_GROUP(AstcToBc3);
DECLARE_SHADER_GROUP(EacR11Snorm);
DECLARE_SHADER_GROUP(EacR11Unorm);
DECLARE_SHADER_GROUP(EacRG11Snorm);
DECLARE_SHADER_GROUP(EacRG11Unorm);
DECLARE_SHADER_GROUP(Etc2RGB8);
DECLARE_SHADER_GROUP(Etc2RGBA8);

#undef DECLARE_SHADER_GROUP

// Only 2D images are transcoded to BC7.
constexpr ShaderGroup kShaderAstcToBc7{
    .shader1D = {.code = nullptr, .size = 0},
    .shader2D = {.code = decompression_shaders::AstcToBc7_2D,
                 .size = sizeof(decompression_shaders::AstcToBc7_2D)},
    .shader3D = {.code = nullptr, .size = 0},
};

// Returns the group of shaders that can decompress a given format, or null if none is found.
// `astcDecoder` picks the group for ASTC formats.
const ShaderGroup* getShaderGroup(VkFormat format, AstcDecoder astcDecoder) {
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
            switch (astcDecoder) {
                case AstcDecoder::Old:
                    return &kShaderAstc;
                case AstcDecoder::NewRgb:
                    return &kShaderAstcToRgb;
                case AstcDecoder::NewBc3:
                    return &kShaderAstcToBc3;
                case AstcDecoder::NewBc7:
                    return &kShaderAstcToBc7;
            }
            return nullptr;
        case VK_FORMAT_EAC_R11_SNORM_BLOCK:
            return &kShaderEacR11Snorm;

        case VK_FORMAT_EAC_R11_UNORM_BLOCK:
            return &kShaderEacR11Unorm;

        case VK_FORMAT_EAC_R11G11_SNORM_BLOCK:
            return &kShaderEacRG11Snorm;

        case VK_FORMAT_EAC_R11G11_UNORM_BLOCK:
            return &kShaderEacRG11Unorm;

        case VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK:
            return &kShaderEtc2RGB8;

        case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK:
            return &kShaderEtc2RGBA8;

        default:
            return nullptr;
    }
}

// Returns the shader that can decompress a given image format and type
const ShaderData* getDecompressionShader(VkFormat format, VkImageType imageType,
                                         AstcDecoder astcDecoder) {
    if (writesBcBlocks(astcDecoder) && imageType != VK_IMAGE_TYPE_2D) return nullptr;
    const ShaderGroup* group = getShaderGroup(format, astcDecoder);
    if (!group) return nullptr;

    switch (imageType) {
        case VK_IMAGE_TYPE_1D:
            return &group->shader1D;
        case VK_IMAGE_TYPE_2D:
            return &group->shader2D;
        case VK_IMAGE_TYPE_3D:
            return &group->shader3D;
        default:
            return nullptr;
    }
}

}  // namespace

const char* string_AstcDecoder(AstcDecoder decoder) {
    switch (decoder) {
        case AstcDecoder::Old:
            return "Old";
        case AstcDecoder::NewRgb:
            return "NewRgb";
        case AstcDecoder::NewBc3:
            return "NewBc3";
        case AstcDecoder::NewBc7:
            return "NewBc7";
    }
    return "Unknown";
}

namespace {
VkExtent2D getAstcBlockSize(VkFormat format) {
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
            return {4, 4};
    }
}

uint32_t isSmallAstcBlock(VkFormat format) {
    switch (format) {
        case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_5x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_5x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_6x5_UNORM_BLOCK:
        case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
        case VK_FORMAT_ASTC_5x4_SRGB_BLOCK:
        case VK_FORMAT_ASTC_5x5_SRGB_BLOCK:
        case VK_FORMAT_ASTC_6x5_SRGB_BLOCK:
            return 1;
        default:
            return 0;
    }
}

struct AstcSpecConstants {
    uint32_t blockSizeX;
    uint32_t blockSizeY;
    uint32_t smallBlock;
};

}  // namespace

// static
std::unique_ptr<GpuDecompressionPipeline> GpuDecompressionPipeline::create(
    VulkanDispatch* vk, VkDevice device, VkFormat compressedFormat,
    VkImageType imageType, AstcDecoder astcDecoder, VkDescriptorSetLayout descriptorSetLayout,
    VkPipelineLayout pipelineLayout) {
    auto pipeline = std::unique_ptr<GpuDecompressionPipeline>(
        new GpuDecompressionPipeline(vk, device, compressedFormat, imageType, astcDecoder,
                                     descriptorSetLayout, pipelineLayout));
    if (!pipeline->initialize()) {
        return nullptr;
    }
    return pipeline;
}

GpuDecompressionPipeline::GpuDecompressionPipeline(VulkanDispatch* vk, VkDevice device,
                                                   VkFormat compressedFormat, VkImageType imageType,
                                                   AstcDecoder astcDecoder,
                                                   VkDescriptorSetLayout descriptorSetLayout,
                                                   VkPipelineLayout pipelineLayout)
    : mVk(vk),
      mDevice(device),
      mCompressedFormat(compressedFormat),
      mImageType(imageType),
      mAstcDecoder(astcDecoder),
      mDescriptorSetLayout(descriptorSetLayout),
      mPipelineLayout(pipelineLayout) {
    GFXSTREAM_INFO("Created GPU decompression pipeline for format %s %s. ASTC decoder: %s",
                   string_VkFormat(mCompressedFormat), string_VkImageType(imageType),
                   isAstc(mCompressedFormat) ? string_AstcDecoder(mAstcDecoder) : "n/a");
}

bool GpuDecompressionPipeline::initialize() {
    const ShaderData* shaderData =
        getDecompressionShader(mCompressedFormat, mImageType, mAstcDecoder);
    if (!shaderData) {
        GFXSTREAM_WARNING("No decompression shader found for format %s and img type %s",
                          string_VkFormat(mCompressedFormat), string_VkImageType(mImageType));
        return false;
    }

    VkShaderModuleCreateInfo shaderInfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = shaderData->size,
        .pCode = shaderData->code,
    };
    VkShaderModule shader;
    VkResult result = mVk->vkCreateShaderModule(mDevice, &shaderInfo, nullptr, &shader);
    if (result != VK_SUCCESS) {
        GFXSTREAM_WARNING("GPU decompression: error calling vkCreateShaderModule: %d", result);
        return false;
    }

    AstcSpecConstants astcSpecData = {};
    uint32_t etc2CompFormat = static_cast<uint32_t>(mCompressedFormat);
    VkSpecializationMapEntry specEntries[3] = {};
    VkSpecializationInfo specInfo = {};
    const VkSpecializationInfo* pSpecInfo = nullptr;

    if (isAstc(mCompressedFormat)) {
        const VkExtent2D blockSize = getAstcBlockSize(mCompressedFormat);
        astcSpecData = {
            .blockSizeX = blockSize.width,
            .blockSizeY = blockSize.height,
            .smallBlock = isSmallAstcBlock(mCompressedFormat),
        };
        specEntries[0] = {
            .constantID = 0,
            .offset = offsetof(AstcSpecConstants, blockSizeX),
            .size = sizeof(uint32_t),
        };
        specEntries[1] = {
            .constantID = 1,
            .offset = offsetof(AstcSpecConstants, blockSizeY),
            .size = sizeof(uint32_t),
        };
        specEntries[2] = {
            .constantID = 2,
            .offset = offsetof(AstcSpecConstants, smallBlock),
            .size = sizeof(uint32_t),
        };
        specInfo = {
            .mapEntryCount = 3,
            .pMapEntries = specEntries,
            .dataSize = sizeof(astcSpecData),
            .pData = &astcSpecData,
        };
        pSpecInfo = &specInfo;
    } else if (isEtc2(mCompressedFormat)) {
        specEntries[0] = {
            .constantID = 0,
            .offset = 0,
            .size = sizeof(uint32_t),
        };
        specInfo = {
            .mapEntryCount = 1,
            .pMapEntries = specEntries,
            .dataSize = sizeof(etc2CompFormat),
            .pData = &etc2CompFormat,
        };
        pSpecInfo = &specInfo;
    }

    VkComputePipelineCreateInfo computePipelineInfo = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        // CompressedImageInfo::decompress() passes the size of the mip level this way.
        .flags = isAstc(mCompressedFormat) && writesBcBlocks(mAstcDecoder)
                     ? VkPipelineCreateFlags{VK_PIPELINE_CREATE_DISPATCH_BASE_BIT}
                     : 0,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = shader,
                  .pName = "main",
                  .pSpecializationInfo = pSpecInfo},
        .layout = mPipelineLayout,
    };
    result = mVk->vkCreateComputePipelines(mDevice, nullptr, 1, &computePipelineInfo, nullptr,
                                           &mPipeline);
    mVk->vkDestroyShaderModule(mDevice, shader, nullptr);
    if (result != VK_SUCCESS) {
        GFXSTREAM_WARNING("GPU decompression: error calling vkCreateComputePipelines: %d", result);
        return false;
    }
    return true;
}

GpuDecompressionPipeline::~GpuDecompressionPipeline() {
    if (!mVk || !mDevice) return;
    mVk->vkDestroyPipeline(mDevice, mPipeline, nullptr);
}

// static
void GpuDecompressionPipelineManager::setAstcDecoder(AstcDecoder value) {
    activeAstcDecoder = value;
}

// static
void GpuDecompressionPipelineManager::setAstcBc3Mode(AstcBc3Mode mode,
                                                       const VkImageFormatProperties& limits) {
    activeAstcBc3Limits = limits;
    activeAstcBc3Mode = mode;
}

// static
AstcBc3Mode GpuDecompressionPipelineManager::astcBc3Mode() { return activeAstcBc3Mode; }

AstcBc3Decision GpuDecompressionPipelineManager::astcBc3Decision(
    const VkImageCreateInfo& createInfo) const {
    return decideAstcBc3(activeAstcBc3Mode, astcBc3ImageDesc(createInfo), &activeAstcBc3Limits,
                         mVk->vkCmdDispatchBase != nullptr);
}

// static
AstcDecoder GpuDecompressionPipelineManager::astcDecoderFor(const AstcBc3Decision& decision) {
    if (decision.output == AstcOutput::Bc3) return AstcDecoder::NewBc3;
    if (decision.output == AstcOutput::Bc7) return AstcDecoder::NewBc7;
    return writesBcBlocks(activeAstcDecoder) ? AstcDecoder::NewRgb : activeAstcDecoder;
}

// static
bool GpuDecompressionPipelineManager::astcBc3PipelineBuilds(VulkanDispatch* vk, VkDevice device,
                                                            AstcBc3Mode mode) {
    if (!vk || device == VK_NULL_HANDLE) return false;
    GpuDecompressionPipelineManager manager(vk, device);
    // These modes only use AstcToBc3_2D or AstcToBc7_2D and the shared decompression layout.
    const AstcDecoder decoder =
        mode == AstcBc3Mode::Bc7 ? AstcDecoder::NewBc7 : AstcDecoder::NewBc3;
    const bool built =
        manager.get(VK_FORMAT_ASTC_4x4_SRGB_BLOCK, VK_IMAGE_TYPE_2D, decoder) != nullptr;
    manager.clear();
    return built;
}

GpuDecompressionPipelineManager::GpuDecompressionPipelineManager(VulkanDispatch* vk,
                                                                 VkDevice device)
    : mVk(vk), mDevice(device) {}

GpuDecompressionPipeline* GpuDecompressionPipelineManager::get(VkFormat compressedFormat,
                                                               VkImageType imageType,
                                                               AstcDecoder astcDecoder) {
    if (!getDecompressionShader(compressedFormat, imageType, astcDecoder)) {
        return nullptr;
    }

    const PipelineKey key = {
        .format = compressedFormat,
        .imageType = imageType,
        .astcDecoder = isAstc(compressedFormat) ? astcDecoder : AstcDecoder::NewRgb,
    };

    auto& pipeline = mPipelines[key];
    if (!pipeline) {
        VkDescriptorSetLayout descriptorSetLayout = getDescriptorSetLayout();
        if (descriptorSetLayout == VK_NULL_HANDLE) return nullptr;

        VkPipelineLayout pipelineLayout = getPipelineLayout();
        if (pipelineLayout == VK_NULL_HANDLE) return nullptr;

        pipeline = GpuDecompressionPipeline::create(mVk, mDevice, compressedFormat, imageType,
                                                    astcDecoder, descriptorSetLayout,
                                                    pipelineLayout);
    }
    return pipeline.get();
}

VkDescriptorSetLayout GpuDecompressionPipelineManager::getDescriptorSetLayout() {
    if (mDescriptorSetLayout != VK_NULL_HANDLE) {
        return mDescriptorSetLayout;
    }

    VkDescriptorSetLayoutBinding dsLayoutBindings[] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo dsLayoutInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = std::size(dsLayoutBindings),
        .pBindings = dsLayoutBindings,
    };
    VkResult result =
        mVk->vkCreateDescriptorSetLayout(mDevice, &dsLayoutInfo, nullptr, &mDescriptorSetLayout);
    if (result != VK_SUCCESS) {
        GFXSTREAM_WARNING("GPU decompression: error calling vkCreateDescriptorSetLayout: %d",
                          result);
        return VK_NULL_HANDLE;
    }
    return mDescriptorSetLayout;
}

VkPipelineLayout GpuDecompressionPipelineManager::getPipelineLayout() {
    if (mPipelineLayout != VK_NULL_HANDLE) {
        return mPipelineLayout;
    }

    VkPipelineLayoutCreateInfo pipelineLayoutInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &mDescriptorSetLayout,
        .pushConstantRangeCount = 0,
        .pPushConstantRanges = nullptr,
    };
    VkResult result =
        mVk->vkCreatePipelineLayout(mDevice, &pipelineLayoutInfo, nullptr, &mPipelineLayout);
    if (result != VK_SUCCESS) {
        GFXSTREAM_WARNING("GPU decompression: error calling vkCreatePipelineLayout: %d", result);
        return VK_NULL_HANDLE;
    }
    return mPipelineLayout;
}

void GpuDecompressionPipelineManager::clear() {
    mPipelines.clear();
    if (mVk && mDevice) {
        mVk->vkDestroyDescriptorSetLayout(mDevice, mDescriptorSetLayout, nullptr);
        mVk->vkDestroyPipelineLayout(mDevice, mPipelineLayout, nullptr);

        mDescriptorSetLayout = VK_NULL_HANDLE;
        mPipelineLayout = VK_NULL_HANDLE;
    }
}

GpuDecompressionPipelineManager::~GpuDecompressionPipelineManager() {
    if (!mPipelines.empty() || mDescriptorSetLayout != VK_NULL_HANDLE ||
        mPipelineLayout != VK_NULL_HANDLE) {
        GFXSTREAM_WARNING(
            "Resource leak: GpuDecompressionPipelineManager is being destroyed but clear() wasn't"
            " called first");
    }
}

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
