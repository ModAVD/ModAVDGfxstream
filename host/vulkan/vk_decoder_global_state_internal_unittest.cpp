// Copyright (c) 2026 The Android Open Source Project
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

// TODO: This file is a temporary studio-only solution for existing unit tests
// that directly inspect or inject VkDecoderGlobalState::Impl internals and
// therefore still #include "vk_decoder_global_state.cpp". Do not add new tests
// here; add new unit tests to the upstream/GitHub version of
// vk_decoder_global_state_unittest.cpp using public VkDecoderGlobalState APIs.

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "gfxstream/BumpPool.h"
#include "gfxstream/host/features.h"
#include "vk_decoder_global_state.cpp"
#include "vk_utils.h"
#include "vulkan_boxed_handles.h"
#include "vulkan_dispatch.h"

namespace gfxstream {
namespace host {
namespace vk {

struct VkDecoderGlobalStateInternalTestPeer {
    VkDecoderGlobalState::Impl impl{VkDecoderGlobalState::Impl::InternalTestTag{}};

    void collectDescriptorPoolIds(gfxstream::base::BumpPool* pool, VkDevice device,
                                  VkDescriptorPool descriptorPool, uint32_t* pPoolIdCount,
                                  uint64_t* pPoolIds) {
        impl.on_vkCollectDescriptorPoolIdsGOOGLE(pool, kInvalidSnapshotApiCallHandle,
                                                 Boxed<VkDevice>(device), descriptorPool,
                                                 pPoolIdCount, pPoolIds);
    }

    VkDescriptorSet getOrAllocateDescriptorSetFromPoolAndId(VulkanDispatch* vk, VkDevice device,
                                                            VkDescriptorPool pool,
                                                            VkDescriptorSetLayout setLayout,
                                                            uint64_t poolId, uint32_t pendingAlloc,
                                                            bool* didAlloc) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.getOrAllocateDescriptorSetFromPoolAndIdLocked(vk, device, pool, setLayout,
                                                                  poolId, pendingAlloc, didAlloc);
    }

    void commitDescriptorSetUpdates(
        gfxstream::base::BumpPool* pool, VulkanDispatch* vk, VkDevice device,
        uint32_t descriptorPoolCount, const VkDescriptorPool* pDescriptorPools,
        uint32_t descriptorSetCount, const VkDescriptorSetLayout* pDescriptorSetLayouts,
        const uint64_t* pDescriptorSetPoolIds, const uint32_t* pDescriptorSetWhichPool,
        const uint32_t* pDescriptorSetPendingAllocation,
        const uint32_t* pDescriptorWriteStartingIndices, uint32_t pendingDescriptorWriteCount,
        const VkWriteDescriptorSet* pPendingDescriptorWrites,
        bool needToUnboxDescriptorSet = false) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        impl.on_vkQueueCommitDescriptorSetUpdatesGOOGLELocked(
            pool, kInvalidSnapshotApiCallHandle, vk, device, descriptorPoolCount, pDescriptorPools,
            descriptorSetCount, pDescriptorSetLayouts, pDescriptorSetPoolIds,
            pDescriptorSetWhichPool, pDescriptorSetPendingAllocation,
            pDescriptorWriteStartingIndices, pendingDescriptorWriteCount, pPendingDescriptorWrites,
            needToUnboxDescriptorSet);
    }

    // Mirrors vkDestroyInstanceImpl: extracts the instance and everything it
    // owns from the Impl info maps.
    InstanceObjects extractInstanceObjectsForCleanupTest(VkInstance unboxedInstance) {
        InstanceObjects instanceObjects;
        std::lock_guard<std::mutex> lock(impl.mMutex);
        impl.extractInstanceAndDependenciesLocked(unboxedInstance, instanceObjects);
        return instanceObjects;
    }

    void destroyInstanceObjects(InstanceObjects& instanceObjects) {
        impl.destroyInstanceObjects(instanceObjects);
    }

    void setSnapshotsEnabled(bool enabled) { impl.mSnapshotsEnabled = enabled; }

    VkDevice registerSnapshotImageTestRig(VulkanDispatch* globalVk, VulkanDispatch* instanceVk,
                                          VulkanDispatch* deviceVk, VkInstance unboxedInstance,
                                          VkPhysicalDevice unboxedPhysicalDevice,
                                          VkDevice unboxedDevice, uint32_t apiVersion,
                                          std::vector<std::string> instanceExtensions = {}) {
        impl.m_vk = globalVk;
        Boxed<VkInstance> boxedInstance = new_boxed_VkInstance(unboxedInstance, instanceVk);
        Boxed<VkPhysicalDevice> boxedPhysDev =
            new_boxed_VkPhysicalDevice(unboxedPhysicalDevice, instanceVk);
        Boxed<VkDevice> boxedDevice = new_boxed_VkDevice(unboxedDevice, deviceVk);

        VkPhysicalDeviceMemoryProperties hostMemProps = {};
        hostMemProps.memoryHeapCount = 1;
        hostMemProps.memoryHeaps[0].size = 64ULL * 1024 * 1024;
        hostMemProps.memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
        hostMemProps.memoryTypeCount = 1;
        hostMemProps.memoryTypes[0].heapIndex = 0;
        hostMemProps.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

        std::lock_guard<std::mutex> lock(impl.mMutex);
        InstanceInfo& instanceInfo = impl.mInstanceInfo[unboxedInstance];
        instanceInfo.apiVersion = apiVersion;
        instanceInfo.enabledExtensionNames = std::move(instanceExtensions);
        instanceInfo.boxed = boxedInstance;
        instanceInfo.boxedPhysicalDevices = {boxedPhysDev};

        PhysicalDeviceInfo& physDevInfo = impl.mPhysdevInfo[unboxedPhysicalDevice];
        physDevInfo.instance = unboxedInstance;
        physDevInfo.props.apiVersion = apiVersion;
        physDevInfo.memoryPropertiesHelper =
            std::make_unique<EmulatedPhysicalDeviceMemoryProperties>(
                hostMemProps, /*hostColorBufferMemoryTypeIndex=*/0, gfxstream::host::FeatureSet{});

        DeviceInfo& devInfo = impl.mDeviceInfo[unboxedDevice];
        devInfo.physicalDevice = unboxedPhysicalDevice;
        devInfo.boxed = boxedDevice;
        devInfo.maxImageDimension2D = 4096;
        devInfo.decompPipelines =
            std::make_unique<GpuDecompressionPipelineManager>(deviceVk, unboxedDevice);
        devInfo.deviceOpTracker = std::make_shared<DeviceOpTracker>(unboxedDevice, deviceVk);
        devInfo.externalFencePool =
            std::make_unique<ExternalFencePool<VulkanDispatch>>(deviceVk, unboxedDevice);
        return boxedDevice.value();
    }

    VkResult createImage(gfxstream::base::BumpPool* pool, VkDevice boxedDevice,
                         const VkImageCreateInfo* pCreateInfo, VkImage* pImage) {
        return impl.on_vkCreateImage(pool, kInvalidSnapshotApiCallHandle,
                                     Boxed<VkDevice>(boxedDevice), pCreateInfo, nullptr, pImage);
    }

    void setBatchedDescriptorSetUpdateEnabled(bool enabled) {
        impl.mBatchedDescriptorSetUpdateEnabled = enabled;
    }

    VkResult createDescriptorSetLayout(Boxed<VkDevice> boxedDevice,
                                       const VkDescriptorSetLayoutCreateInfo* createInfo,
                                       Boxed<VkDescriptorSetLayout>* outBoxedLayout) {
        VkDescriptorSetLayout rawLayout = VK_NULL_HANDLE;
        VkResult res = impl.on_vkCreateDescriptorSetLayout(
            nullptr, kInvalidSnapshotApiCallHandle, boxedDevice, createInfo, nullptr, &rawLayout);
        *outBoxedLayout = Boxed<VkDescriptorSetLayout>(rawLayout);
        return res;
    }

    void destroyDescriptorSetLayout(Boxed<VkDevice> boxedDevice,
                                    VkDescriptorSetLayout unboxedLayout) {
        impl.on_vkDestroyDescriptorSetLayout(nullptr, kInvalidSnapshotApiCallHandle, boxedDevice,
                                             unboxedLayout, nullptr);
    }

    VkResult createDescriptorPool(Boxed<VkDevice> boxedDevice,
                                  const VkDescriptorPoolCreateInfo* createInfo,
                                  Boxed<VkDescriptorPool>* outBoxedPool) {
        VkDescriptorPool rawPool = VK_NULL_HANDLE;
        VkResult res = impl.on_vkCreateDescriptorPool(nullptr, kInvalidSnapshotApiCallHandle,
                                                      boxedDevice, createInfo, nullptr, &rawPool);
        *outBoxedPool = Boxed<VkDescriptorPool>(rawPool);
        return res;
    }

    VkResult resetDescriptorPool(Boxed<VkDevice> boxedDevice, VkDescriptorPool unboxedPool) {
        return impl.on_vkResetDescriptorPool(nullptr, kInvalidSnapshotApiCallHandle, boxedDevice,
                                             unboxedPool, 0);
    }

    void destroyDescriptorPool(Boxed<VkDevice> boxedDevice, VkDescriptorPool unboxedPool) {
        impl.on_vkDestroyDescriptorPool(nullptr, kInvalidSnapshotApiCallHandle, boxedDevice,
                                        unboxedPool, nullptr);
    }

    VkResult allocateDescriptorSets(Boxed<VkDevice> boxedDevice,
                                    const VkDescriptorSetAllocateInfo* allocInfo,
                                    VkDescriptorSet* outBoxedSets) {
        return impl.on_vkAllocateDescriptorSets(nullptr, kInvalidSnapshotApiCallHandle, boxedDevice,
                                                allocInfo, outBoxedSets);
    }

    VkResult freeDescriptorSets(Boxed<VkDevice> boxedDevice, VkDescriptorPool unboxedPool,
                                uint32_t count, const VkDescriptorSet* unboxedSets) {
        return impl.on_vkFreeDescriptorSets(nullptr, kInvalidSnapshotApiCallHandle, boxedDevice,
                                            unboxedPool, count, unboxedSets);
    }

    void updateDescriptorSets(gfxstream::base::BumpPool* pool, Boxed<VkDevice> boxedDevice,
                              uint32_t writeCount, const VkWriteDescriptorSet* writes,
                              uint32_t copyCount, const VkCopyDescriptorSet* copies) {
        impl.on_vkUpdateDescriptorSets(pool, kInvalidSnapshotApiCallHandle, boxedDevice, writeCount,
                                       writes, copyCount, copies);
    }

    void registerPreallocatedPoolWithState(VkDevice unboxedDevice, VkDescriptorPool unboxedPool,
                                           Boxed<VkDescriptorPool> boxedPool, uint32_t maxSets,
                                           VkDescriptorType type, uint32_t descriptorCount,
                                           std::vector<Boxed<VkDescriptorSet>> preallocatedIds) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        DescriptorPoolInfo info = {};
        info.device = unboxedDevice;
        info.boxed = boxedPool;
        info.maxSets = maxSets;
        info.usedSets = 0;
        info.pools.push_back({type, descriptorCount, 0});
        info.preallocatedBoxedSets = std::move(preallocatedIds);
        impl.mDescriptorPoolInfo[unboxedPool] = std::move(info);
    }

    uint32_t descriptorPoolUsedSets(VkDescriptorPool unboxedPool) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mDescriptorPoolInfo.at(unboxedPool).usedSets;
    }

    uint32_t descriptorPoolUsedCount(VkDescriptorPool unboxedPool, size_t poolIdx = 0) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mDescriptorPoolInfo.at(unboxedPool).pools.at(poolIdx).used;
    }

    size_t sparseBindingWriteCount(VkDescriptorSet unboxedSet, uint32_t binding) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mDescriptorSetInfo.at(unboxedSet).allWrites.at(binding).size();
    }

    bool sparseBindingHasImageView(VkDescriptorSet unboxedSet, uint32_t binding, uint32_t elem,
                                   VkImageView expectedView) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        const auto& map = impl.mDescriptorSetInfo.at(unboxedSet).allWrites.at(binding);
        auto it = map.find(elem);
        return it != map.end() &&
               it->second.writeType == DescriptorSetInfo::DescriptorWriteType::ImageInfo &&
               it->second.imageInfo.imageView == expectedView;
    }

    void setGuestVulkanOnly(bool enabled) { impl.mGuestVulkanOnly = enabled; }

    void registerCommandBuffer(VkCommandBuffer unboxedCmdBuf, Boxed<VkCommandBuffer> boxedCmdBuf) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        CommandBufferInfo& cmdInfo = impl.mCommandBufferInfo[unboxedCmdBuf];
        cmdInfo.boxed = boxedCmdBuf;
    }

    void cmdBindDescriptorSets(Boxed<VkCommandBuffer> boxedCmdBuf,
                               VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout,
                               uint32_t firstSet, uint32_t descriptorSetCount,
                               const VkDescriptorSet* pDescriptorSets, uint32_t dynamicOffsetCount,
                               const uint32_t* pDynamicOffsets) {
        impl.on_vkCmdBindDescriptorSets(nullptr, kInvalidSnapshotApiCallHandle, boxedCmdBuf,
                                        pipelineBindPoint, layout, firstSet, descriptorSetCount,
                                        pDescriptorSets, dynamicOffsetCount, pDynamicOffsets);
    }

    CommandBufferInfo commandBufferInfo(VkCommandBuffer unboxedCmdBuf) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mCommandBufferInfo.at(unboxedCmdBuf);
    }

    bool needsShadowImageBindForTest(VulkanDispatch* vk, VkDevice unboxedDevice,
                                     VkImage unboxedImage, HandleType boundColorBuffer) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        MemoryInfo memInfo = {};
        memInfo.device = unboxedDevice;
        memInfo.boundColorBuffer = boundColorBuffer;
        const ImageInfo* imgInfo = gfxstream::base::find(impl.mImageInfo, unboxedImage);
        return impl.needsShadowImageBindLocked(vk, unboxedDevice, &memInfo, unboxedImage, imgInfo);
    }

    void attachCompressInfoForTest(VkDevice unboxedDevice, VkImage unboxedImage) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        ImageInfo& imgInfo = impl.mImageInfo.at(unboxedImage);
        imgInfo.compressInfo = std::make_unique<CompressedImageInfo>(unboxedDevice);
        imgInfo.compressInfo->setOutputImage(unboxedImage);
    }

    void attachAnbInfoForTest(VkImage unboxedImage) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        ImageInfo& imgInfo = impl.mImageInfo.at(unboxedImage);
        imgInfo.anbInfo = std::unique_ptr<AndroidNativeBufferInfo>(new AndroidNativeBufferInfo());
    }

    bool performShadowImageBindForTest(VulkanDispatch* vk, VkDevice unboxedDevice,
                                       VkDeviceMemory unboxedMemory, uint32_t memoryIndex,
                                       VkDeviceSize memorySize, VkImage* unboxedImage,
                                       VkDeviceSize memoryOffset = 0) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        DeviceInfo* devInfo = gfxstream::base::find(impl.mDeviceInfo, unboxedDevice);
        MemoryInfo memInfo = {};
        memInfo.device = unboxedDevice;
        memInfo.memoryIndex = memoryIndex;
        memInfo.size = memorySize;
        ImageInfo* imgInfo = gfxstream::base::find(impl.mImageInfo, *unboxedImage);
        return impl.performShadowImageBindLocked(vk, unboxedDevice, devInfo, &memInfo, unboxedImage,
                                                 &imgInfo, unboxedMemory, memoryOffset);
    }

    VkImageTiling imageTiling(VkImage unboxedImage) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mImageInfo.at(unboxedImage).imageCreateInfoShallow.tiling;
    }

    VkImageUsageFlags imageUsage(VkImage unboxedImage) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mImageInfo.at(unboxedImage).imageCreateInfoShallow.usage;
    }

    bool isShadowedImage(VkImage unboxedImage) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return std::holds_alternative<ImageInfo::ShadowedImageMemory>(
            impl.mImageInfo.at(unboxedImage).memoryState);
    }

    void setupShadowImageBarrierScenarioForTest(
        VkDevice unboxedDevice, VkCommandBuffer unboxedCmdBuf, VkImage optimalImage,
        VkImage linearImage, VkDeviceMemory linearMem, VkDeviceMemory optimalMem,
        bool markRenderedInCmdBuffer,
        VkImageLayout preBarrierLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        DeviceInfo& devInfo = impl.mDeviceInfo[unboxedDevice];
        devInfo.emulateTextureEtc2 = false;
        devInfo.emulateTextureAstc = false;

        ImageInfo& imgInfo = impl.mImageInfo[optimalImage];
        imgInfo.device = unboxedDevice;
        imgInfo.imageCreateInfoShallow.extent = {64, 64, 1};
        imgInfo.layout = markRenderedInCmdBuffer ? preBarrierLayout : VK_IMAGE_LAYOUT_UNDEFINED;
        imgInfo.memoryState = ImageInfo::ShadowedImageMemory{
            .linearImage = linearImage,
            .linearImageMemory = linearMem,
            .linearImageLayout = VK_IMAGE_LAYOUT_PREINITIALIZED,
            .optimalImage = optimalImage,
            .optimalImageMemory = optimalMem,
        };

        CommandBufferInfo& cmdInfo = impl.mCommandBufferInfo[unboxedCmdBuf];
        cmdInfo = {};
        cmdInfo.device = unboxedDevice;
        if (markRenderedInCmdBuffer) {
            cmdInfo.renderedShadowImages.insert(optimalImage);
            cmdInfo.imageLayouts[optimalImage] = preBarrierLayout;
        }
    }

    void setupColorBufferImageForTest(VkDevice unboxedDevice, VkCommandBuffer unboxedCmdBuf,
                                      VkImage unboxedImage, HandleType colorBuffer) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        impl.mDeviceInfo[unboxedDevice];
        ImageInfo& imgInfo = impl.mImageInfo[unboxedImage];
        imgInfo.device = unboxedDevice;
        imgInfo.boundColorBuffer = colorBuffer;
        CommandBufferInfo& cmdInfo = impl.mCommandBufferInfo[unboxedCmdBuf];
        cmdInfo.reset();
        cmdInfo.device = unboxedDevice;
    }

    void cmdPipelineBarrierForTest(Boxed<VkCommandBuffer> boxedCmdBuf,
                                   VkImageMemoryBarrier* barrier) {
        gfxstream::base::BumpPool pool;
        impl.on_vkCmdPipelineBarrier(&pool, kInvalidSnapshotApiCallHandle, boxedCmdBuf,
                                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                                     nullptr, 1, barrier);
    }

    void cmdPipelineBarrier2ForTest(Boxed<VkCommandBuffer> boxedCmdBuf,
                                    VkImageMemoryBarrier2* barrier2) {
        gfxstream::base::BumpPool pool;
        VkDependencyInfo depInfo = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .pNext = nullptr,
            .dependencyFlags = 0,
            .memoryBarrierCount = 0,
            .pMemoryBarriers = nullptr,
            .bufferMemoryBarrierCount = 0,
            .pBufferMemoryBarriers = nullptr,
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = barrier2,
        };
        impl.on_vkCmdPipelineBarrier2(&pool, kInvalidSnapshotApiCallHandle, boxedCmdBuf, &depInfo);
    }

    bool isImageMarkedRenderedInCmdBuffer(VkCommandBuffer unboxedCmdBuf, VkImage optimalImage) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        const auto& set = impl.mCommandBufferInfo.at(unboxedCmdBuf).renderedShadowImages;
        return set.find(optimalImage) != set.end();
    }

    void registerMappedMemoryForTest(VkDeviceMemory unboxedMemory, void* hostPtr,
                                     VkDeviceSize size) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        MemoryInfo info = {};
        info.ptr = hostPtr;
        info.size = size;
        impl.mMemoryInfo[unboxedMemory] = std::move(info);
    }

    void setGlDirectMemEnabledForTest(bool enabled) {
        impl.mTestFeatures.GlDirectMem.setEnabled(enabled);
    }

    void setUseOldMemoryCleanupPathForTest(bool enabled) {
        impl.mUseOldMemoryCleanupPath = enabled;
    }

    void* memoryPageAlignedHva(VkDeviceMemory unboxedMemory) {
        std::lock_guard<std::mutex> lock(impl.mMutex);
        return impl.mMemoryInfo.at(unboxedMemory).pageAlignedHva;
    }

    VkResult mapMemoryForTest(Boxed<VkDevice> boxedDevice, VkDeviceMemory unboxedMemory,
                              VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags,
                              void** ppData) {
        gfxstream::base::BumpPool pool;
        return impl.on_vkMapMemory(&pool, kInvalidSnapshotApiCallHandle, boxedDevice, unboxedMemory,
                                   offset, size, flags, ppData);
    }

    VkResult mapMemory2ForTest(Boxed<VkDevice> boxedDevice, const VkMemoryMapInfo* pMemoryMapInfo,
                               void** ppData) {
        gfxstream::base::BumpPool pool;
        return impl.on_vkMapMemory2(&pool, kInvalidSnapshotApiCallHandle, boxedDevice,
                                    pMemoryMapInfo, ppData);
    }

    VkResult mapMemoryIntoAddressSpaceForTest(Boxed<VkDevice> boxedDevice,
                                              VkDeviceMemory unboxedMemory, uint64_t* pAddress) {
        gfxstream::base::BumpPool pool;
        return impl.on_vkMapMemoryIntoAddressSpaceGOOGLE(&pool, kInvalidSnapshotApiCallHandle,
                                                         boxedDevice, unboxedMemory, pAddress);
    }
};

namespace {

TEST(VkDecoderGlobalStateBindlessDescriptorTest,
     VariableDescriptorCountPoolValidationAndDefaultZero) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setBatchedDescriptorSetUpdateEnabled(true);

    static uint64_t sNextHandle = 0xe100'0000ULL;
    VulkanDispatch deviceVk = {};
    deviceVk.vkCreateDescriptorSetLayout = [](VkDevice, const VkDescriptorSetLayoutCreateInfo*,
                                              const VkAllocationCallbacks*,
                                              VkDescriptorSetLayout* pSetLayout) -> VkResult {
        *pSetLayout = reinterpret_cast<VkDescriptorSetLayout>(++sNextHandle);
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorSetLayout = [](VkDevice, VkDescriptorSetLayout,
                                               const VkAllocationCallbacks*) {};
    deviceVk.vkAllocateDescriptorSets = [](VkDevice, const VkDescriptorSetAllocateInfo* ci,
                                           VkDescriptorSet* pSets) -> VkResult {
        for (uint32_t i = 0; i < ci->descriptorSetCount; ++i) {
            pSets[i] = reinterpret_cast<VkDescriptorSet>(++sNextHandle);
        }
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorPool = [](VkDevice, VkDescriptorPool,
                                          const VkAllocationCallbacks*) {};

    VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xe001'0000ULL);
    Boxed<VkDevice> boxedDevice = new_boxed_VkDevice(unboxedDevice, &deviceVk);
    VkDescriptorPool unboxedPool = reinterpret_cast<VkDescriptorPool>(0xe002'0000ULL);
    Boxed<VkDescriptorPool> boxedPool = new_boxed_non_dispatchable_VkDescriptorPool(unboxedPool);
    peer.registerPreallocatedPoolWithState(unboxedDevice, unboxedPool, boxedPool, /*maxSets=*/3,
                                           VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                           /*descriptorCount=*/64, {});

    VkDescriptorSetLayoutBinding binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .descriptorCount = 500000,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorBindingFlags bindingFlag = VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = 1,
        .pBindingFlags = &bindingFlag,
    };
    VkDescriptorSetLayoutCreateInfo layoutCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &flagsCi,
        .bindingCount = 1,
        .pBindings = &binding,
    };
    Boxed<VkDescriptorSetLayout> boxedLayout;
    ASSERT_EQ(VK_SUCCESS, peer.createDescriptorSetLayout(boxedDevice, &layoutCi, &boxedLayout));
    VkDescriptorSetLayout unboxedLayout = unbox_VkDescriptorSetLayout(boxedLayout);

    // Exceeding pool capacity via explicit variable count fails validation.
    uint32_t tooMany = 128;
    VkDescriptorSetVariableDescriptorCountAllocateInfo varAi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
        .descriptorSetCount = 1,
        .pDescriptorCounts = &tooMany,
    };
    VkDescriptorSetAllocateInfo allocCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = &varAi,
        .descriptorPool = unboxedPool,
        .descriptorSetCount = 1,
        .pSetLayouts = &unboxedLayout,
    };
    VkDescriptorSet boxedSet1 = VK_NULL_HANDLE;
    EXPECT_EQ(VK_ERROR_OUT_OF_POOL_MEMORY,
              peer.allocateDescriptorSets(boxedDevice, &allocCi, &boxedSet1));
    EXPECT_EQ(0u, peer.descriptorPoolUsedSets(unboxedPool));

    // Requesting 16 descriptors from a 500k max-bound layout succeeds and charges 16.
    uint32_t validCount = 16;
    varAi.pDescriptorCounts = &validCount;
    ASSERT_EQ(VK_SUCCESS, peer.allocateDescriptorSets(boxedDevice, &allocCi, &boxedSet1));
    EXPECT_EQ(1u, peer.descriptorPoolUsedSets(unboxedPool));
    EXPECT_EQ(16u, peer.descriptorPoolUsedCount(unboxedPool));

    // Omitting VkDescriptorSetVariableDescriptorCountAllocateInfo defaults the variable count to 0.
    allocCi.pNext = nullptr;
    VkDescriptorSet boxedSet2 = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, peer.allocateDescriptorSets(boxedDevice, &allocCi, &boxedSet2));
    EXPECT_EQ(2u, peer.descriptorPoolUsedSets(unboxedPool));
    EXPECT_EQ(16u, peer.descriptorPoolUsedCount(unboxedPool));

    peer.destroyDescriptorPool(boxedDevice, unboxedPool);
    delete_VkDescriptorPool(boxedPool);
    peer.destroyDescriptorSetLayout(boxedDevice, unboxedLayout);
    delete_VkDescriptorSetLayout(boxedLayout);
    delete_VkDevice(boxedDevice);
}

TEST(VkDecoderGlobalStateBindlessDescriptorTest,
     NonPreallocatedBoxedSetsDoNotLeakUnderBatchedMode) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setBatchedDescriptorSetUpdateEnabled(true);
    const uint64_t baselineHandles = sBoxedHandleManager.getHandlesCount();

    static uint64_t sNextHandle = 0xe200'0000ULL;
    VulkanDispatch deviceVk = {};
    deviceVk.vkCreateDescriptorSetLayout = [](VkDevice, const VkDescriptorSetLayoutCreateInfo*,
                                              const VkAllocationCallbacks*,
                                              VkDescriptorSetLayout* pSetLayout) -> VkResult {
        *pSetLayout = reinterpret_cast<VkDescriptorSetLayout>(++sNextHandle);
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorSetLayout = [](VkDevice, VkDescriptorSetLayout,
                                               const VkAllocationCallbacks*) {};
    deviceVk.vkAllocateDescriptorSets = [](VkDevice, const VkDescriptorSetAllocateInfo* ci,
                                           VkDescriptorSet* pSets) -> VkResult {
        for (uint32_t i = 0; i < ci->descriptorSetCount; ++i) {
            pSets[i] = reinterpret_cast<VkDescriptorSet>(++sNextHandle);
        }
        return VK_SUCCESS;
    };
    deviceVk.vkFreeDescriptorSets = [](VkDevice, VkDescriptorPool, uint32_t,
                                       const VkDescriptorSet*) -> VkResult { return VK_SUCCESS; };
    deviceVk.vkResetDescriptorPool = [](VkDevice, VkDescriptorPool,
                                        VkDescriptorPoolResetFlags) -> VkResult {
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorPool = [](VkDevice, VkDescriptorPool,
                                          const VkAllocationCallbacks*) {};

    VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xe201'0000ULL);
    Boxed<VkDevice> boxedDevice = new_boxed_VkDevice(unboxedDevice, &deviceVk);
    VkDescriptorPool unboxedPool = reinterpret_cast<VkDescriptorPool>(0xe202'0000ULL);
    Boxed<VkDescriptorPool> boxedPool = new_boxed_non_dispatchable_VkDescriptorPool(unboxedPool);
    Boxed<VkDescriptorSet> preallocSlot =
        new_boxed_non_dispatchable_VkDescriptorSet(VK_NULL_HANDLE);
    uint64_t preallocId = preallocSlot.toRaw();
    peer.registerPreallocatedPoolWithState(unboxedDevice, unboxedPool, boxedPool, /*maxSets=*/4,
                                           VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                           /*descriptorCount=*/64, {preallocSlot});

    VkDescriptorSetLayoutBinding binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .descriptorCount = 1024,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorBindingFlags bindingFlag = VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = 1,
        .pBindingFlags = &bindingFlag,
    };
    VkDescriptorSetLayoutCreateInfo layoutCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &flagsCi,
        .bindingCount = 1,
        .pBindings = &binding,
    };
    Boxed<VkDescriptorSetLayout> boxedLayout;
    ASSERT_EQ(VK_SUCCESS, peer.createDescriptorSetLayout(boxedDevice, &layoutCi, &boxedLayout));
    VkDescriptorSetLayout unboxedLayout = unbox_VkDescriptorSetLayout(boxedLayout);

    uint32_t varCount = 8;
    VkDescriptorSetVariableDescriptorCountAllocateInfo varAi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
        .descriptorSetCount = 1,
        .pDescriptorCounts = &varCount,
    };
    VkDescriptorSetAllocateInfo allocCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = &varAi,
        .descriptorPool = unboxedPool,
        .descriptorSetCount = 1,
        .pSetLayouts = &unboxedLayout,
    };

    // 1. Individual free deletes non-preallocated boxed handle.
    VkDescriptorSet boxedSync1 = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, peer.allocateDescriptorSets(boxedDevice, &allocCi, &boxedSync1));
    VkDescriptorSet unboxedSync1 = unbox_VkDescriptorSet(Boxed<VkDescriptorSet>(boxedSync1));
    ASSERT_EQ(VK_SUCCESS, peer.freeDescriptorSets(boxedDevice, unboxedPool, 1, &unboxedSync1));
    EXPECT_FALSE(sBoxedHandleManager.isLive(Boxed<VkDescriptorSet>(boxedSync1)));
    EXPECT_TRUE(sBoxedHandleManager.isLive(preallocSlot));
    EXPECT_EQ(0u, peer.descriptorPoolUsedSets(unboxedPool));
    EXPECT_EQ(0u, peer.descriptorPoolUsedCount(unboxedPool));

    // 2. Pool reset deletes non-preallocated boxed handle while keeping preallocated slot alive.
    VkDescriptorSet boxedSync2 = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, peer.allocateDescriptorSets(boxedDevice, &allocCi, &boxedSync2));
    bool didAlloc = false;
    VkDescriptorSet preallocUnboxed = peer.getOrAllocateDescriptorSetFromPoolAndId(
        &deviceVk, unboxedDevice, unboxedPool, unboxedLayout, preallocId,
        /*pendingAlloc=*/1, &didAlloc);
    ASSERT_NE(VK_NULL_HANDLE, preallocUnboxed);
    EXPECT_EQ(preallocSlot, unboxed_to_boxed(preallocUnboxed));
    ASSERT_EQ(VK_SUCCESS, peer.resetDescriptorPool(boxedDevice, unboxedPool));
    EXPECT_FALSE(sBoxedHandleManager.isLive(Boxed<VkDescriptorSet>(boxedSync2)));
    EXPECT_EQ(std::optional<UnboxedHandle>{kNullUnboxedHandle},
              sBoxedHandleManager.getUnderlying(preallocSlot));
    EXPECT_EQ(Boxed<VkDescriptorSet>(), unboxed_to_boxed(preallocUnboxed));
    EXPECT_EQ(0u, peer.descriptorPoolUsedSets(unboxedPool));

    // 3. Pool destroy deletes both non-preallocated and preallocated boxed handles.
    VkDescriptorSet boxedSync3 = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, peer.allocateDescriptorSets(boxedDevice, &allocCi, &boxedSync3));
    peer.destroyDescriptorPool(boxedDevice, unboxedPool);
    EXPECT_FALSE(sBoxedHandleManager.isLive(Boxed<VkDescriptorSet>(boxedSync3)));
    EXPECT_FALSE(sBoxedHandleManager.isLive(preallocSlot));

    delete_VkDescriptorPool(boxedPool);
    peer.destroyDescriptorSetLayout(boxedDevice, unboxedLayout);
    delete_VkDescriptorSetLayout(boxedLayout);
    delete_VkDevice(boxedDevice);
    EXPECT_EQ(baselineHandles, sBoxedHandleManager.getHandlesCount());
}

TEST(VkDecoderGlobalStateBindlessDescriptorTest, ReallocatingPoolIdAndSparseDescriptorCopy) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setBatchedDescriptorSetUpdateEnabled(true);
    gfxstream::base::BumpPool bumpPool;

    static uint64_t sNextHandle = 0xe300'0000ULL;
    VulkanDispatch deviceVk = {};
    deviceVk.vkCreateDescriptorSetLayout = [](VkDevice, const VkDescriptorSetLayoutCreateInfo*,
                                              const VkAllocationCallbacks*,
                                              VkDescriptorSetLayout* pSetLayout) -> VkResult {
        *pSetLayout = reinterpret_cast<VkDescriptorSetLayout>(++sNextHandle);
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorSetLayout = [](VkDevice, VkDescriptorSetLayout,
                                               const VkAllocationCallbacks*) {};
    deviceVk.vkAllocateDescriptorSets = [](VkDevice, const VkDescriptorSetAllocateInfo* ci,
                                           VkDescriptorSet* pSets) -> VkResult {
        for (uint32_t i = 0; i < ci->descriptorSetCount; ++i) {
            pSets[i] = reinterpret_cast<VkDescriptorSet>(++sNextHandle);
        }
        return VK_SUCCESS;
    };
    deviceVk.vkFreeDescriptorSets = [](VkDevice, VkDescriptorPool, uint32_t,
                                       const VkDescriptorSet*) -> VkResult { return VK_SUCCESS; };
    static VkDescriptorSet sLastDriverUpdatedDstSet = VK_NULL_HANDLE;
    sLastDriverUpdatedDstSet = VK_NULL_HANDLE;
    deviceVk.vkUpdateDescriptorSets = [](VkDevice, uint32_t writeCount,
                                         const VkWriteDescriptorSet* pWrites, uint32_t,
                                         const VkCopyDescriptorSet*) {
        if (writeCount > 0 && pWrites != nullptr) {
            sLastDriverUpdatedDstSet = pWrites[0].dstSet;
        }
    };
    deviceVk.vkDestroyDescriptorPool = [](VkDevice, VkDescriptorPool,
                                          const VkAllocationCallbacks*) {};

    VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xe301'0000ULL);
    Boxed<VkDevice> boxedDevice = new_boxed_VkDevice(unboxedDevice, &deviceVk);
    VkDescriptorPool unboxedPool = reinterpret_cast<VkDescriptorPool>(0xe302'0000ULL);
    Boxed<VkDescriptorPool> boxedPool = new_boxed_non_dispatchable_VkDescriptorPool(unboxedPool);
    Boxed<VkDescriptorSet> preallocSlot =
        new_boxed_non_dispatchable_VkDescriptorSet(VK_NULL_HANDLE);
    uint64_t preallocId = preallocSlot.toRaw();
    peer.registerPreallocatedPoolWithState(unboxedDevice, unboxedPool, boxedPool, /*maxSets=*/4,
                                           VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                           /*descriptorCount=*/500000, {preallocSlot});

    VkDescriptorSetLayoutBinding fixedBinding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .descriptorCount = 4,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayoutCreateInfo fixedLayoutCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &fixedBinding,
    };
    Boxed<VkDescriptorSetLayout> boxedFixedLayout;
    ASSERT_EQ(VK_SUCCESS,
              peer.createDescriptorSetLayout(boxedDevice, &fixedLayoutCi, &boxedFixedLayout));
    VkDescriptorSetLayout unboxedFixedLayout = unbox_VkDescriptorSetLayout(boxedFixedLayout);

    // Re-realizing the same poolId releases previous pool accounting instead of double-charging.
    bool didAlloc = false;
    ASSERT_NE(VK_NULL_HANDLE,
              peer.getOrAllocateDescriptorSetFromPoolAndId(&deviceVk, unboxedDevice, unboxedPool,
                                                           unboxedFixedLayout, preallocId,
                                                           /*pendingAlloc=*/1, &didAlloc));
    EXPECT_EQ(1u, peer.descriptorPoolUsedSets(unboxedPool));
    EXPECT_EQ(4u, peer.descriptorPoolUsedCount(unboxedPool));

    ASSERT_NE(VK_NULL_HANDLE,
              peer.getOrAllocateDescriptorSetFromPoolAndId(&deviceVk, unboxedDevice, unboxedPool,
                                                           unboxedFixedLayout, preallocId,
                                                           /*pendingAlloc=*/1, &didAlloc));
    EXPECT_EQ(1u, peer.descriptorPoolUsedSets(unboxedPool));
    EXPECT_EQ(4u, peer.descriptorPoolUsedCount(unboxedPool));

    // Sparse high-index write and copy keep per-binding storage O(written descriptors).
    VkDescriptorSetLayoutBinding bindlessBinding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .descriptorCount = 200000,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorBindingFlags varFlag = VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = 1,
        .pBindingFlags = &varFlag,
    };
    VkDescriptorSetLayoutCreateInfo bindlessLayoutCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &flagsCi,
        .bindingCount = 1,
        .pBindings = &bindlessBinding,
    };
    Boxed<VkDescriptorSetLayout> boxedBindlessLayout;
    ASSERT_EQ(VK_SUCCESS,
              peer.createDescriptorSetLayout(boxedDevice, &bindlessLayoutCi, &boxedBindlessLayout));
    VkDescriptorSetLayout unboxedBindlessLayout = unbox_VkDescriptorSetLayout(boxedBindlessLayout);

    uint32_t varCounts[2] = {200000, 200000};
    VkDescriptorSetVariableDescriptorCountAllocateInfo varAi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
        .descriptorSetCount = 2,
        .pDescriptorCounts = varCounts,
    };
    VkDescriptorSetLayout layouts[2] = {unboxedBindlessLayout, unboxedBindlessLayout};
    VkDescriptorSetAllocateInfo allocCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = &varAi,
        .descriptorPool = unboxedPool,
        .descriptorSetCount = 2,
        .pSetLayouts = layouts,
    };
    VkDescriptorSet boxedSets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    ASSERT_EQ(VK_SUCCESS, peer.allocateDescriptorSets(boxedDevice, &allocCi, boxedSets));
    VkDescriptorSet srcSet = unbox_VkDescriptorSet(Boxed<VkDescriptorSet>(boxedSets[0]));
    VkDescriptorSet dstSet = unbox_VkDescriptorSet(Boxed<VkDescriptorSet>(boxedSets[1]));

    VkImageView fakeView = reinterpret_cast<VkImageView>(0xe399'0000ULL);
    VkDescriptorImageInfo imgInfo = {
        .imageView = fakeView,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = srcSet,
        .dstBinding = 0,
        .dstArrayElement = 123456,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .pImageInfo = &imgInfo,
    };
    VkCopyDescriptorSet copy = {
        .sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET,
        .srcSet = srcSet,
        .srcBinding = 0,
        .srcArrayElement = 123456,
        .dstSet = dstSet,
        .dstBinding = 0,
        .dstArrayElement = 199999,
        .descriptorCount = 1,
    };
    peer.updateDescriptorSets(&bumpPool, boxedDevice, 1, &write, 1, &copy);

    EXPECT_EQ(1u, peer.sparseBindingWriteCount(srcSet, 0));
    EXPECT_EQ(1u, peer.sparseBindingWriteCount(dstSet, 0));
    EXPECT_TRUE(peer.sparseBindingHasImageView(dstSet, 0, 199999, fakeView));

    // Snapshot load replays writes with boxed dstSet and pendingAlloc = 0; verify
    // needToUnboxDescriptorSet unboxes dstSet to the underlying host VkDescriptorSet.
    uint64_t boxedDstId = reinterpret_cast<uint64_t>(boxedSets[1]);
    uint32_t whichPool = 0;
    uint32_t pendingAlloc = 0;
    uint32_t writeStartIdx = 0;
    VkWriteDescriptorSet snapshotWrite = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = boxedSets[1],
        .dstBinding = 0,
        .dstArrayElement = 77777,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .pImageInfo = &imgInfo,
    };
    peer.commitDescriptorSetUpdates(&bumpPool, &deviceVk, unboxedDevice, 1, &unboxedPool, 1,
                                    &unboxedBindlessLayout, &boxedDstId, &whichPool, &pendingAlloc,
                                    &writeStartIdx, 1, &snapshotWrite,
                                    /*needToUnboxDescriptorSet=*/true);
    EXPECT_EQ(dstSet, sLastDriverUpdatedDstSet);
    EXPECT_TRUE(peer.sparseBindingHasImageView(dstSet, 0, 77777, fakeView));

    peer.destroyDescriptorPool(boxedDevice, unboxedPool);
    delete_VkDescriptorPool(boxedPool);
    peer.destroyDescriptorSetLayout(boxedDevice, unboxedFixedLayout);
    delete_VkDescriptorSetLayout(boxedFixedLayout);
    peer.destroyDescriptorSetLayout(boxedDevice, unboxedBindlessLayout);
    delete_VkDescriptorSetLayout(boxedBindlessLayout);
    delete_VkDevice(boxedDevice);
}

TEST(VkDecoderGlobalStateBindlessDescriptorTest,
     BatchedPoolCreateUnpatchedFallbackAndInlineUniformBlock) {
    const size_t baselineHandles = sBoxedHandleManager.getHandlesCount();
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setBatchedDescriptorSetUpdateEnabled(true);
    gfxstream::base::BumpPool bumpPool;

    static uint64_t sNextHandle = 0xe400'0000ULL;
    static bool sFailNextAlloc = false;
    static uint32_t sLastSeenDriverVarCount = 0;
    sFailNextAlloc = false;
    sLastSeenDriverVarCount = 0;

    VulkanDispatch deviceVk = {};
    deviceVk.vkCreateDescriptorPool = [](VkDevice, const VkDescriptorPoolCreateInfo*,
                                         const VkAllocationCallbacks*,
                                         VkDescriptorPool* pPool) -> VkResult {
        *pPool = reinterpret_cast<VkDescriptorPool>(++sNextHandle);
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorPool = [](VkDevice, VkDescriptorPool,
                                          const VkAllocationCallbacks*) {};
    deviceVk.vkCreateDescriptorSetLayout = [](VkDevice, const VkDescriptorSetLayoutCreateInfo*,
                                              const VkAllocationCallbacks*,
                                              VkDescriptorSetLayout* pSetLayout) -> VkResult {
        *pSetLayout = reinterpret_cast<VkDescriptorSetLayout>(++sNextHandle);
        return VK_SUCCESS;
    };
    deviceVk.vkDestroyDescriptorSetLayout = [](VkDevice, VkDescriptorSetLayout,
                                               const VkAllocationCallbacks*) {};
    deviceVk.vkAllocateDescriptorSets = [](VkDevice, const VkDescriptorSetAllocateInfo* ci,
                                           VkDescriptorSet* pSets) -> VkResult {
        if (sFailNextAlloc) {
            return VK_ERROR_OUT_OF_POOL_MEMORY;
        }
        const auto* varInfo =
            vk_find_struct<VkDescriptorSetVariableDescriptorCountAllocateInfo>(ci);
        sLastSeenDriverVarCount =
            (varInfo && varInfo->descriptorSetCount > 0 && varInfo->pDescriptorCounts)
                ? varInfo->pDescriptorCounts[0]
                : 0xffffffffu;
        for (uint32_t i = 0; i < ci->descriptorSetCount; ++i) {
            pSets[i] = reinterpret_cast<VkDescriptorSet>(++sNextHandle);
        }
        return VK_SUCCESS;
    };
    deviceVk.vkFreeDescriptorSets = [](VkDevice, VkDescriptorPool, uint32_t,
                                       const VkDescriptorSet*) -> VkResult { return VK_SUCCESS; };
    deviceVk.vkUpdateDescriptorSets = [](VkDevice, uint32_t, const VkWriteDescriptorSet*, uint32_t,
                                         const VkCopyDescriptorSet*) {};

    VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xe401'0000ULL);
    Boxed<VkDevice> boxedDevice = new_boxed_VkDevice(unboxedDevice, &deviceVk);

    // 1. on_vkCreateDescriptorPool uses mBatchedDescriptorSetUpdateEnabled without requiring
    // m_vkEmulation and mints preallocatedBoxedSets.
    VkDescriptorPoolSize poolSizes[2] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 16},
        {VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 64},
    };
    VkDescriptorPoolCreateInfo poolCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 3,
        .poolSizeCount = 2,
        .pPoolSizes = poolSizes,
    };
    Boxed<VkDescriptorPool> boxedPool;
    ASSERT_EQ(VK_SUCCESS, peer.createDescriptorPool(boxedDevice, &poolCi, &boxedPool));
    VkDescriptorPool unboxedPool = unbox_VkDescriptorPool(boxedPool);

    uint32_t poolIdCount = 0;
    peer.collectDescriptorPoolIds(&bumpPool, boxedDevice.value(), unboxedPool, &poolIdCount,
                                  nullptr);
    ASSERT_EQ(3u, poolIdCount);
    std::vector<uint64_t> poolIds(poolIdCount, 0);
    peer.collectDescriptorPoolIds(&bumpPool, boxedDevice.value(), unboxedPool, &poolIdCount,
                                  poolIds.data());

    // 2. Unpatched batched guest allocating a variable-count layout via poolId gets a clamped
    // VkDescriptorSetVariableDescriptorCountAllocateInfo accounting for fixed same-type bindings.
    VkDescriptorSetLayoutBinding mixedBindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 100, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    VkDescriptorBindingFlags mixedFlags[2] = {
        0,
        VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT,
    };
    VkDescriptorSetLayoutBindingFlagsCreateInfo mixedFlagsCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = 2,
        .pBindingFlags = mixedFlags,
    };
    VkDescriptorSetLayoutCreateInfo mixedLayoutCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &mixedFlagsCi,
        .bindingCount = 2,
        .pBindings = mixedBindings,
    };
    Boxed<VkDescriptorSetLayout> boxedMixedLayout;
    ASSERT_EQ(VK_SUCCESS,
              peer.createDescriptorSetLayout(boxedDevice, &mixedLayoutCi, &boxedMixedLayout));
    VkDescriptorSetLayout unboxedMixedLayout = unbox_VkDescriptorSetLayout(boxedMixedLayout);

    // 3. Driver allocation failure does not corrupt pool accounting or mDescriptorSetInfo.
    sFailNextAlloc = true;
    bool didAlloc = true;
    EXPECT_EQ(VK_NULL_HANDLE,
              peer.getOrAllocateDescriptorSetFromPoolAndId(&deviceVk, unboxedDevice, unboxedPool,
                                                           unboxedMixedLayout, poolIds[0],
                                                           /*pendingAlloc=*/1, &didAlloc));
    EXPECT_FALSE(didAlloc);
    EXPECT_EQ(0u, peer.descriptorPoolUsedSets(unboxedPool));
    EXPECT_EQ(0u, peer.descriptorPoolUsedCount(unboxedPool));

    sFailNextAlloc = false;
    VkDescriptorSet fallbackSet = peer.getOrAllocateDescriptorSetFromPoolAndId(
        &deviceVk, unboxedDevice, unboxedPool, unboxedMixedLayout, poolIds[0],
        /*pendingAlloc=*/1, &didAlloc);
    ASSERT_NE(VK_NULL_HANDLE, fallbackSet);
    EXPECT_TRUE(didAlloc);
    EXPECT_EQ(12u, sLastSeenDriverVarCount);
    EXPECT_EQ(16u, peer.descriptorPoolUsedCount(unboxedPool, 0));

    // 4. Zero-count InlineUniformBlock write does not wrap into a higher binding or abort the
    // remaining writes in the batch, and valid InlineUniformBlock copies do not wrap either.
    VkDescriptorSetLayoutBinding iubBindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 0, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo iubLayoutCi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = iubBindings,
    };
    Boxed<VkDescriptorSetLayout> boxedIubLayout;
    ASSERT_EQ(VK_SUCCESS,
              peer.createDescriptorSetLayout(boxedDevice, &iubLayoutCi, &boxedIubLayout));
    VkDescriptorSetLayout unboxedIubLayout = unbox_VkDescriptorSetLayout(boxedIubLayout);

    ASSERT_EQ(VK_SUCCESS, peer.freeDescriptorSets(boxedDevice, unboxedPool, 1, &fallbackSet));
    VkDescriptorSet iubSet = peer.getOrAllocateDescriptorSetFromPoolAndId(
        &deviceVk, unboxedDevice, unboxedPool, unboxedIubLayout, poolIds[0], /*pendingAlloc=*/1,
        &didAlloc);
    ASSERT_NE(VK_NULL_HANDLE, iubSet);

    uint8_t iubBytes[4] = {1, 2, 3, 4};
    VkWriteDescriptorSetInlineUniformBlock iubWriteNext = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK,
        .dataSize = 4,
        .pData = iubBytes,
    };
    VkImageView expectedImg = reinterpret_cast<VkImageView>(0xe499'0001ULL);
    VkDescriptorImageInfo imgInfo = {
        .imageView = expectedImg,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet batchWrites[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = &iubWriteNext,
            .dstSet = iubSet,
            .dstBinding = 0,
            .dstArrayElement = 0,
            .descriptorCount = 4,
            .descriptorType = VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = iubSet,
            .dstBinding = 1,
            .dstArrayElement = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .pImageInfo = &imgInfo,
        },
    };
    peer.updateDescriptorSets(&bumpPool, boxedDevice, 2, batchWrites, 0, nullptr);
    EXPECT_EQ(0u, peer.sparseBindingWriteCount(iubSet, 0));
    EXPECT_EQ(1u, peer.sparseBindingWriteCount(iubSet, 1));
    EXPECT_TRUE(peer.sparseBindingHasImageView(iubSet, 1, 1, expectedImg));

    peer.destroyDescriptorPool(boxedDevice, unboxedPool);
    delete_VkDescriptorPool(boxedPool);
    peer.destroyDescriptorSetLayout(boxedDevice, unboxedMixedLayout);
    delete_VkDescriptorSetLayout(boxedMixedLayout);
    peer.destroyDescriptorSetLayout(boxedDevice, unboxedIubLayout);
    delete_VkDescriptorSetLayout(boxedIubLayout);
    delete_VkDevice(boxedDevice);
    EXPECT_EQ(baselineHandles, sBoxedHandleManager.getHandlesCount());
}

TEST(VkDecoderGlobalStateCmdBindDescriptorSetsTest,
     GuestVulkanOnlySkipsAllDescriptorSetsAndGraphicsTracking) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setGuestVulkanOnly(true);

    static int sBindCalls = 0;
    sBindCalls = 0;
    VulkanDispatch deviceVk = {};
    deviceVk.vkCmdBindDescriptorSets = [](VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout,
                                          uint32_t, uint32_t, const VkDescriptorSet*, uint32_t,
                                          const uint32_t*) { ++sBindCalls; };

    VkCommandBuffer unboxedCmdBuf = reinterpret_cast<VkCommandBuffer>(0xc001'0000ULL);
    Boxed<VkCommandBuffer> boxedCmdBuf = new_boxed_VkCommandBuffer(unboxedCmdBuf, &deviceVk);
    peer.registerCommandBuffer(unboxedCmdBuf, boxedCmdBuf);

    VkPipelineLayout graphicsLayout = reinterpret_cast<VkPipelineLayout>(0xc002'0000ULL);
    VkPipelineLayout computeLayout = reinterpret_cast<VkPipelineLayout>(0xc003'0000ULL);
    VkDescriptorSet graphicsSet = reinterpret_cast<VkDescriptorSet>(0xc004'0000ULL);
    VkDescriptorSet computeSet = reinterpret_cast<VkDescriptorSet>(0xc005'0000ULL);
    uint32_t dynamicOffset = 64;

    peer.cmdBindDescriptorSets(boxedCmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsLayout,
                               /*firstSet=*/0, /*descriptorSetCount=*/1, &graphicsSet,
                               /*dynamicOffsetCount=*/1, &dynamicOffset);
    EXPECT_EQ(1, sBindCalls);
    CommandBufferInfo info = peer.commandBufferInfo(unboxedCmdBuf);
    EXPECT_TRUE(info.allDescriptorSets.empty());
    EXPECT_EQ(VK_NULL_HANDLE, info.descriptorLayout);
    EXPECT_TRUE(info.currentDescriptorSets.empty());
    EXPECT_TRUE(info.dynamicOffsets.empty());

    peer.cmdBindDescriptorSets(boxedCmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, computeLayout,
                               /*firstSet=*/2, /*descriptorSetCount=*/1, &computeSet,
                               /*dynamicOffsetCount=*/1, &dynamicOffset);
    EXPECT_EQ(2, sBindCalls);
    info = peer.commandBufferInfo(unboxedCmdBuf);
    EXPECT_TRUE(info.allDescriptorSets.empty());
    EXPECT_EQ(computeLayout, info.descriptorLayout);
    EXPECT_EQ(2u, info.firstSet);
    EXPECT_THAT(info.currentDescriptorSets, ::testing::ElementsAre(computeSet));
    EXPECT_THAT(info.dynamicOffsets, ::testing::ElementsAre(dynamicOffset));

    delete_VkCommandBuffer(boxedCmdBuf);
}

TEST(VkDecoderGlobalStateCmdBindDescriptorSetsTest,
     DefaultModeTracksAllDescriptorSetsForGraphicsAndCompute) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setGuestVulkanOnly(false);

    static int sBindCalls = 0;
    sBindCalls = 0;
    VulkanDispatch deviceVk = {};
    deviceVk.vkCmdBindDescriptorSets = [](VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout,
                                          uint32_t, uint32_t, const VkDescriptorSet*, uint32_t,
                                          const uint32_t*) { ++sBindCalls; };

    VkCommandBuffer unboxedCmdBuf = reinterpret_cast<VkCommandBuffer>(0xc011'0000ULL);
    Boxed<VkCommandBuffer> boxedCmdBuf = new_boxed_VkCommandBuffer(unboxedCmdBuf, &deviceVk);
    peer.registerCommandBuffer(unboxedCmdBuf, boxedCmdBuf);

    VkPipelineLayout graphicsLayout = reinterpret_cast<VkPipelineLayout>(0xc012'0000ULL);
    VkPipelineLayout computeLayout = reinterpret_cast<VkPipelineLayout>(0xc013'0000ULL);
    VkDescriptorSet graphicsSet = reinterpret_cast<VkDescriptorSet>(0xc014'0000ULL);
    VkDescriptorSet computeSet = reinterpret_cast<VkDescriptorSet>(0xc015'0000ULL);
    uint32_t dynamicOffset = 128;

    peer.cmdBindDescriptorSets(boxedCmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsLayout,
                               /*firstSet=*/1, /*descriptorSetCount=*/1, &graphicsSet,
                               /*dynamicOffsetCount=*/1, &dynamicOffset);
    EXPECT_EQ(1, sBindCalls);
    CommandBufferInfo info = peer.commandBufferInfo(unboxedCmdBuf);
    EXPECT_THAT(info.allDescriptorSets, ::testing::UnorderedElementsAre(graphicsSet));
    EXPECT_EQ(VK_NULL_HANDLE, info.descriptorLayout);
    EXPECT_TRUE(info.currentDescriptorSets.empty());
    EXPECT_TRUE(info.dynamicOffsets.empty());

    peer.cmdBindDescriptorSets(boxedCmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, computeLayout,
                               /*firstSet=*/3, /*descriptorSetCount=*/1, &computeSet,
                               /*dynamicOffsetCount=*/1, &dynamicOffset);
    EXPECT_EQ(2, sBindCalls);
    info = peer.commandBufferInfo(unboxedCmdBuf);
    EXPECT_THAT(info.allDescriptorSets, ::testing::UnorderedElementsAre(graphicsSet, computeSet));
    EXPECT_EQ(computeLayout, info.descriptorLayout);
    EXPECT_EQ(3u, info.firstSet);
    EXPECT_THAT(info.currentDescriptorSets, ::testing::ElementsAre(computeSet));
    EXPECT_THAT(info.dynamicOffsets, ::testing::ElementsAre(dynamicOffset));

    delete_VkCommandBuffer(boxedCmdBuf);
}

class VkDecoderGlobalStateSnapshotImageFlagsTest : public ::testing::Test {
   protected:
    static constexpr VkImageUsageFlags kTransferUsage =
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    void SetUp() override {
        mBaselineHandles = sBoxedHandleManager.getHandlesCount();
        sLastCreatedUsage = 0;
        sNextImageId = 0xe100'0000ULL;
        sFormatProps = {
            .maxExtent = {4096, 4096, 256},
            .maxMipLevels = 12,
            .maxArrayLayers = 256,
            .sampleCounts = VK_SAMPLE_COUNT_1_BIT,
            .maxResourceSize = 1ULL << 30,
        };

        mInstanceVk.vkDestroyInstance = [](VkInstance, const VkAllocationCallbacks*) {};
        mDeviceVk.vkDestroyDevice = [](VkDevice, const VkAllocationCallbacks*) {};
        mDeviceVk.vkDeviceWaitIdle = [](VkDevice) -> VkResult { return VK_SUCCESS; };
        mDeviceVk.vkCreateImage = [](VkDevice, const VkImageCreateInfo* pCreateInfo,
                                     const VkAllocationCallbacks*, VkImage* pImage) -> VkResult {
            sLastCreatedUsage = pCreateInfo->usage;
            *pImage = reinterpret_cast<VkImage>(sNextImageId++);
            return VK_SUCCESS;
        };
        mDeviceVk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) {};
        mDeviceVk.vkDestroyDescriptorSetLayout = [](VkDevice, VkDescriptorSetLayout,
                                                    const VkAllocationCallbacks*) {};
        mDeviceVk.vkDestroyPipelineLayout = [](VkDevice, VkPipelineLayout,
                                               const VkAllocationCallbacks*) {};
        mInstanceVk.vkGetPhysicalDeviceImageFormatProperties =
            [](VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling, VkImageUsageFlags,
               VkImageCreateFlags, VkImageFormatProperties* pProps) -> VkResult {
            *pProps = sFormatProps;
            return VK_SUCCESS;
        };
        mPeer.setSnapshotsEnabled(true);
    }

    void TearDown() override {
        InstanceObjects instanceObjects = mPeer.extractInstanceObjectsForCleanupTest(mUnboxedInst);
        mPeer.destroyInstanceObjects(instanceObjects);
        EXPECT_EQ(mBaselineHandles, sBoxedHandleManager.getHandlesCount());
    }

    VkDevice registerRig() {
        return mPeer.registerSnapshotImageTestRig(&mGlobalVk, &mInstanceVk, &mDeviceVk,
                                                  mUnboxedInst, mUnboxedPhysDev, mUnboxedDev,
                                                  VK_API_VERSION_1_1);
    }

    static VkImageCreateInfo makeBaseImageCreateInfo(VkImageUsageFlags usage) {
        return VkImageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = {64, 64, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
    }

    VkDecoderGlobalStateInternalTestPeer mPeer;
    VulkanDispatch mGlobalVk = {};
    VulkanDispatch mInstanceVk = {};
    VulkanDispatch mDeviceVk = {};
    gfxstream::base::BumpPool mPool;
    uint64_t mBaselineHandles = 0;

    VkInstance mUnboxedInst = reinterpret_cast<VkInstance>(0xe001'0000ULL);
    VkPhysicalDevice mUnboxedPhysDev = reinterpret_cast<VkPhysicalDevice>(0xe002'0000ULL);
    VkDevice mUnboxedDev = reinterpret_cast<VkDevice>(0xe003'0000ULL);

    static inline VkImageUsageFlags sLastCreatedUsage = 0;
    static inline VkImageFormatProperties sFormatProps = {};
    static inline uint64_t sNextImageId = 0xe100'0000ULL;
};

TEST_F(VkDecoderGlobalStateSnapshotImageFlagsTest,
       ShadowImageBindReplacesOptimalWithLinearWhenSnapshotsEnabled) {
    VkDevice boxedDevice = registerRig();
    mInstanceVk.vkGetPhysicalDeviceFormatProperties = [](VkPhysicalDevice, VkFormat,
                                                         VkFormatProperties* pFormatProperties) {
        *pFormatProperties = {};
        pFormatProperties->linearTilingFeatures =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    };
    static VkImageUsageFlags sLastLinearCreatedUsage = 0;
    static VkImageUsageFlags sDisallowedLinearUsage = 0;
    sLastLinearCreatedUsage = 0;
    sDisallowedLinearUsage = kTransferUsage;
    mDeviceVk.vkCreateImage = [](VkDevice, const VkImageCreateInfo* pCreateInfo,
                                 const VkAllocationCallbacks*, VkImage* pImage) -> VkResult {
        sLastCreatedUsage = pCreateInfo->usage;
        if (pCreateInfo->tiling == VK_IMAGE_TILING_LINEAR) {
            sLastLinearCreatedUsage = pCreateInfo->usage;
            // Simulate a host ICD whose linearTilingFeatures support COLOR_ATTACHMENT/SAMPLED
            // without the disallowed transfer usage: linear replacement must not inherit
            // snapshot-injected transfer usage validated only for VK_IMAGE_TILING_OPTIMAL.
            if ((pCreateInfo->usage & sDisallowedLinearUsage) != 0) {
                return VK_ERROR_FORMAT_NOT_SUPPORTED;
            }
        }
        *pImage = reinterpret_cast<VkImage>(sNextImageId++);
        return VK_SUCCESS;
    };
    mDeviceVk.vkGetImageMemoryRequirements = [](VkDevice, VkImage,
                                                VkMemoryRequirements* pMemoryRequirements) {
        pMemoryRequirements->size = 4096;
        pMemoryRequirements->alignment = 256;
        pMemoryRequirements->memoryTypeBits = 0x1;
    };
    static VkImage sBoundImage = VK_NULL_HANDLE;
    sBoundImage = VK_NULL_HANDLE;
    mDeviceVk.vkBindImageMemory = [](VkDevice, VkImage image, VkDeviceMemory,
                                     VkDeviceSize) -> VkResult {
        sBoundImage = image;
        return VK_SUCCESS;
    };

    const VkImageUsageFlags guestUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImageCreateInfo ci = makeBaseImageCreateInfo(guestUsage);
    VkImage rawBoxedImage = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, mPeer.createImage(&mPool, boxedDevice, &ci, &rawBoxedImage));
    EXPECT_EQ(guestUsage | kTransferUsage, sLastCreatedUsage);
    Boxed<VkImage> boxedImage(rawBoxedImage);
    VkImage originalUnboxedImage = unbox_VkImage(boxedImage);
    ASSERT_NE(VK_NULL_HANDLE, originalUnboxedImage);
    EXPECT_EQ(VK_IMAGE_TILING_OPTIMAL, mPeer.imageTiling(originalUnboxedImage));

    VkDeviceMemory unboxedMem = reinterpret_cast<VkDeviceMemory>(0xe200'0000ULL);
    VkImage currentUnboxedImage = originalUnboxedImage;
    ASSERT_TRUE(mPeer.performShadowImageBindForTest(&mDeviceVk, mUnboxedDev, unboxedMem,
                                                    /*memoryIndex=*/0, /*memorySize=*/4096,
                                                    &currentUnboxedImage));
    EXPECT_NE(originalUnboxedImage, currentUnboxedImage);
    EXPECT_EQ(currentUnboxedImage, sBoundImage);
    EXPECT_EQ(currentUnboxedImage, unbox_VkImage(boxedImage));
    EXPECT_EQ(boxedImage, unboxed_to_boxed_non_dispatchable_VkImage(currentUnboxedImage));
    EXPECT_EQ(VK_IMAGE_TILING_LINEAR, mPeer.imageTiling(currentUnboxedImage));
    EXPECT_EQ(guestUsage, sLastLinearCreatedUsage);
    EXPECT_EQ(guestUsage, mPeer.imageUsage(currentUnboxedImage));
    EXPECT_FALSE(mPeer.isShadowedImage(currentUnboxedImage));

    // Guest-requested TRANSFER_SRC_BIT must be preserved while snapshot-injected TRANSFER_DST_BIT
    // is omitted on the linear replacement image.
    sDisallowedLinearUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageUsageFlags guestUsageWithTransferSrc =
        guestUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImageCreateInfo ciWithTransferSrc = makeBaseImageCreateInfo(guestUsageWithTransferSrc);
    VkImage rawBoxedImage2 = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS,
              mPeer.createImage(&mPool, boxedDevice, &ciWithTransferSrc, &rawBoxedImage2));
    EXPECT_EQ(guestUsage | kTransferUsage, sLastCreatedUsage);
    Boxed<VkImage> boxedImage2(rawBoxedImage2);
    VkImage originalUnboxedImage2 = unbox_VkImage(boxedImage2);
    VkImage currentUnboxedImage2 = originalUnboxedImage2;
    ASSERT_TRUE(mPeer.performShadowImageBindForTest(&mDeviceVk, mUnboxedDev, unboxedMem,
                                                    /*memoryIndex=*/0, /*memorySize=*/4096,
                                                    &currentUnboxedImage2));
    EXPECT_NE(originalUnboxedImage2, currentUnboxedImage2);
    EXPECT_EQ(guestUsageWithTransferSrc, sLastLinearCreatedUsage);
    EXPECT_EQ(guestUsageWithTransferSrc, mPeer.imageUsage(currentUnboxedImage2));
    EXPECT_FALSE(mPeer.isShadowedImage(currentUnboxedImage2));
}

TEST_F(VkDecoderGlobalStateSnapshotImageFlagsTest,
       ShadowImageBindSkipsLinearReplacementWhenCompressInfoOrAnbInfoPresent) {
    VkDevice boxedDevice = registerRig();
    mInstanceVk.vkGetPhysicalDeviceFormatProperties = [](VkPhysicalDevice, VkFormat,
                                                         VkFormatProperties* pFormatProperties) {
        *pFormatProperties = {};
        pFormatProperties->linearTilingFeatures =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    };
    mDeviceVk.vkGetImageMemoryRequirements = [](VkDevice, VkImage,
                                                VkMemoryRequirements* pMemoryRequirements) {
        pMemoryRequirements->size = 4096;
        pMemoryRequirements->alignment = 256;
        pMemoryRequirements->memoryTypeBits = 0x1;
    };
    static uint64_t sNextAllocMemId = 0xe300'0000ULL;
    mDeviceVk.vkAllocateMemory = [](VkDevice, const VkMemoryAllocateInfo*,
                                    const VkAllocationCallbacks*,
                                    VkDeviceMemory* pMemory) -> VkResult {
        *pMemory = reinterpret_cast<VkDeviceMemory>(sNextAllocMemId++);
        return VK_SUCCESS;
    };
    mDeviceVk.vkFreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    mDeviceVk.vkBindImageMemory = [](VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) -> VkResult {
        return VK_SUCCESS;
    };
    static std::unordered_map<VkImage, int> sDestroyCounts;
    sDestroyCounts.clear();
    mDeviceVk.vkDestroyImage = [](VkDevice, VkImage image, const VkAllocationCallbacks*) {
        ++sDestroyCounts[image];
    };

    const VkImageCreateInfo ci =
        makeBaseImageCreateInfo(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    const VkDeviceMemory unboxedMem = reinterpret_cast<VkDeviceMemory>(0xe200'0000ULL);

    // 1. Image owning CompressedImageInfo must be excluded from needsShadowImageBindLocked and
    // must never have its mOutputImage destroyed/replaced by performShadowImageBindLocked.
    VkImage rawCompressedBoxed = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, mPeer.createImage(&mPool, boxedDevice, &ci, &rawCompressedBoxed));
    const VkImage compressedOutputImage = unbox_VkImage(Boxed<VkImage>(rawCompressedBoxed));
    mPeer.attachCompressInfoForTest(mUnboxedDev, compressedOutputImage);

    EXPECT_FALSE(mPeer.needsShadowImageBindForTest(&mDeviceVk, mUnboxedDev, compressedOutputImage,
                                                   /*boundColorBuffer=*/1));
    VkImage currentCompressedImage = compressedOutputImage;
    ASSERT_TRUE(mPeer.performShadowImageBindForTest(&mDeviceVk, mUnboxedDev, unboxedMem,
                                                    /*memoryIndex=*/0, /*memorySize=*/4096,
                                                    &currentCompressedImage));
    EXPECT_EQ(compressedOutputImage, currentCompressedImage);
    EXPECT_EQ(0, sDestroyCounts[compressedOutputImage]);

    // 2. Image owning AndroidNativeBufferInfo must also be excluded from needsShadowImageBindLocked
    // and linear replacement.
    VkImage rawAnbBoxed = VK_NULL_HANDLE;
    ASSERT_EQ(VK_SUCCESS, mPeer.createImage(&mPool, boxedDevice, &ci, &rawAnbBoxed));
    const VkImage anbImage = unbox_VkImage(Boxed<VkImage>(rawAnbBoxed));
    mPeer.attachAnbInfoForTest(anbImage);

    EXPECT_FALSE(mPeer.needsShadowImageBindForTest(&mDeviceVk, mUnboxedDev, anbImage,
                                                   /*boundColorBuffer=*/1));
    VkImage currentAnbImage = anbImage;
    ASSERT_TRUE(mPeer.performShadowImageBindForTest(&mDeviceVk, mUnboxedDev, unboxedMem,
                                                    /*memoryIndex=*/0, /*memorySize=*/4096,
                                                    &currentAnbImage));
    EXPECT_EQ(anbImage, currentAnbImage);
    EXPECT_EQ(0, sDestroyCounts[anbImage]);
}

TEST(VkDecoderGlobalStateShadowImageBarrierTest,
     PostRenderBarrierFromUndefinedIsTreatedAsReleaseInsteadOfAcquire) {
    struct RecordedEvent {
        enum class Kind { ImageBarrier, CopyImage } kind;
        VkImage image = VK_NULL_HANDLE;
        VkImageLayout oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageLayout newLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage copySrc = VK_NULL_HANDLE;
        VkImage copyDst = VK_NULL_HANDLE;
    };
    static std::vector<RecordedEvent> sEvents;

    VkDecoderGlobalStateInternalTestPeer peer;
    VulkanDispatch vk = {};
    vk.vkCmdPipelineBarrier = [](VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags,
                                 VkDependencyFlags, uint32_t, const VkMemoryBarrier*, uint32_t,
                                 const VkBufferMemoryBarrier*, uint32_t imageMemoryBarrierCount,
                                 const VkImageMemoryBarrier* pImageMemoryBarriers) {
        for (uint32_t i = 0; i < imageMemoryBarrierCount; ++i) {
            sEvents.push_back({
                .kind = RecordedEvent::Kind::ImageBarrier,
                .image = pImageMemoryBarriers[i].image,
                .oldLayout = pImageMemoryBarriers[i].oldLayout,
                .newLayout = pImageMemoryBarriers[i].newLayout,
            });
        }
    };
    vk.vkCmdPipelineBarrier2 = [](VkCommandBuffer, const VkDependencyInfo* pDependencyInfo) {
        for (uint32_t i = 0; i < pDependencyInfo->imageMemoryBarrierCount; ++i) {
            sEvents.push_back({
                .kind = RecordedEvent::Kind::ImageBarrier,
                .image = pDependencyInfo->pImageMemoryBarriers[i].image,
                .oldLayout = pDependencyInfo->pImageMemoryBarriers[i].oldLayout,
                .newLayout = pDependencyInfo->pImageMemoryBarriers[i].newLayout,
            });
        }
    };
    vk.vkCmdCopyImage = [](VkCommandBuffer, VkImage srcImage, VkImageLayout, VkImage dstImage,
                           VkImageLayout, uint32_t, const VkImageCopy*) {
        sEvents.push_back({
            .kind = RecordedEvent::Kind::CopyImage,
            .copySrc = srcImage,
            .copyDst = dstImage,
        });
    };

    VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xf001'0000ULL);
    VkCommandBuffer unboxedCmdBuf = reinterpret_cast<VkCommandBuffer>(0xf002'0000ULL);
    VkImage optimalImage = reinterpret_cast<VkImage>(0xf003'0000ULL);
    VkImage linearImage = reinterpret_cast<VkImage>(0xf004'0000ULL);
    VkDeviceMemory linearMem = reinterpret_cast<VkDeviceMemory>(0xf005'0000ULL);
    VkDeviceMemory optimalMem = reinterpret_cast<VkDeviceMemory>(0xf006'0000ULL);

    Boxed<VkCommandBuffer> boxedCmdBuf = new_boxed_VkCommandBuffer(unboxedCmdBuf, &vk);
    struct CmdBufCleanup {
        Boxed<VkCommandBuffer> handle;
        ~CmdBufCleanup() { delete_VkCommandBuffer(handle); }
    } cleanup{boxedCmdBuf};

    auto runBarrier = [&](bool useSync2) {
        if (useSync2) {
            VkImageMemoryBarrier2 barrier2 = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .pNext = nullptr,
                .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = optimalImage,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };
            peer.cmdPipelineBarrier2ForTest(boxedCmdBuf, &barrier2);
        } else {
            VkImageMemoryBarrier barrier = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = optimalImage,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };
            peer.cmdPipelineBarrierForTest(boxedCmdBuf, &barrier);
        }
    };

    for (const bool useSync2 : {false, true}) {
        SCOPED_TRACE(useSync2 ? "vkCmdPipelineBarrier2" : "vkCmdPipelineBarrier");

        // When optimalImage has NOT been rendered to in this command buffer, transitioning from
        // UNDEFINED to SHADER_READ_ONLY_OPTIMAL acquires from linearImage -> optimalImage and
        // keeps oldLayout = VK_IMAGE_LAYOUT_UNDEFINED on the initial host barrier.
        sEvents.clear();
        peer.setupShadowImageBarrierScenarioForTest(unboxedDevice, unboxedCmdBuf, optimalImage,
                                                    linearImage, linearMem, optimalMem,
                                                    /*markRenderedInCmdBuffer=*/false);
        runBarrier(useSync2);
        ASSERT_GE(sEvents.size(), 4u);
        EXPECT_EQ(RecordedEvent::Kind::ImageBarrier, sEvents[0].kind);
        EXPECT_EQ(optimalImage, sEvents[0].image);
        EXPECT_EQ(VK_IMAGE_LAYOUT_UNDEFINED, sEvents[0].oldLayout);
        EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sEvents[0].newLayout);

        auto copyIt = std::find_if(sEvents.begin(), sEvents.end(), [](const RecordedEvent& e) {
            return e.kind == RecordedEvent::Kind::CopyImage;
        });
        ASSERT_NE(sEvents.end(), copyIt);
        EXPECT_EQ(linearImage, copyIt->copySrc);
        EXPECT_EQ(optimalImage, copyIt->copyDst);

        // When optimalImage HAS been rendered to in this command buffer, transitioning to
        // SHADER_READ_ONLY_OPTIMAL with guest oldLayout = UNDEFINED must:
        // 1. Rewrite the initial host barrier's oldLayout to the pre-barrier host layout (not
        //    VK_IMAGE_LAYOUT_UNDEFINED, which would let the host driver discard optimalImage
        //    before the release copy).
        // 2. Release optimalImage -> linearImage rather than acquiring linearImage ->
        //    optimalImage.
        for (const VkImageLayout preBarrierLayout :
             {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL}) {
            SCOPED_TRACE(preBarrierLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                             ? "pre_layout_color_attachment"
                             : "pre_layout_general");
            sEvents.clear();
            peer.setupShadowImageBarrierScenarioForTest(
                unboxedDevice, unboxedCmdBuf, optimalImage, linearImage, linearMem, optimalMem,
                /*markRenderedInCmdBuffer=*/true, preBarrierLayout);
            runBarrier(useSync2);
            ASSERT_GE(sEvents.size(), 4u);
            EXPECT_EQ(RecordedEvent::Kind::ImageBarrier, sEvents[0].kind);
            EXPECT_EQ(optimalImage, sEvents[0].image);
            EXPECT_EQ(preBarrierLayout, sEvents[0].oldLayout);
            EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sEvents[0].newLayout);

            copyIt = std::find_if(sEvents.begin(), sEvents.end(), [](const RecordedEvent& e) {
                return e.kind == RecordedEvent::Kind::CopyImage;
            });
            ASSERT_NE(sEvents.end(), copyIt);
            EXPECT_GT(copyIt, sEvents.begin());
            EXPECT_EQ(optimalImage, copyIt->copySrc);
            EXPECT_EQ(linearImage, copyIt->copyDst);
            EXPECT_FALSE(peer.isImageMarkedRenderedInCmdBuffer(unboxedCmdBuf, optimalImage));
        }
    }
}

TEST(VkDecoderGlobalStateColorBufferReleaseTest, TracksLayoutOfReleasedColorBuffers) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setGuestVulkanOnly(true);

    VulkanDispatch vk = {};
    vk.vkCmdPipelineBarrier = [](VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags,
                                 VkDependencyFlags, uint32_t, const VkMemoryBarrier*, uint32_t,
                                 const VkBufferMemoryBarrier*, uint32_t,
                                 const VkImageMemoryBarrier*) {};
    vk.vkCmdPipelineBarrier2 = [](VkCommandBuffer, const VkDependencyInfo*) {};

    vk.vkCmdCopyImage = [](VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout,
                           uint32_t, const VkImageCopy*) {};

    constexpr HandleType kColorBuffer = 7;
    constexpr HandleType kShadowedColorBuffer = 8;
    VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xf101'0000ULL);
    VkCommandBuffer unboxedCmdBuf = reinterpret_cast<VkCommandBuffer>(0xf102'0000ULL);
    const VkImage plainImage = reinterpret_cast<VkImage>(0xf103'0000ULL);
    const VkImage shadowedImage = reinterpret_cast<VkImage>(0xf104'0000ULL);
    VkImage linearImage = reinterpret_cast<VkImage>(0xf105'0000ULL);
    VkDeviceMemory linearMem = reinterpret_cast<VkDeviceMemory>(0xf106'0000ULL);
    VkDeviceMemory optimalMem = reinterpret_cast<VkDeviceMemory>(0xf107'0000ULL);
    VkImage image = plainImage;
    Boxed<VkCommandBuffer> boxedCmdBuf = new_boxed_VkCommandBuffer(unboxedCmdBuf, &vk);
    peer.setupColorBufferImageForTest(unboxedDevice, unboxedCmdBuf, image, kColorBuffer);

    auto transfer = [&](bool useSync2, VkImageLayout layout, uint32_t from, uint32_t to) {
        if (useSync2) {
            VkImageMemoryBarrier2 barrier2 = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .oldLayout = layout,
                .newLayout = layout,
                .srcQueueFamilyIndex = from,
                .dstQueueFamilyIndex = to,
                .image = image,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };
            peer.cmdPipelineBarrier2ForTest(boxedCmdBuf, &barrier2);
        } else {
            VkImageMemoryBarrier barrier = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = layout,
                .newLayout = layout,
                .srcQueueFamilyIndex = from,
                .dstQueueFamilyIndex = to,
                .image = image,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };
            peer.cmdPipelineBarrierForTest(boxedCmdBuf, &barrier);
        }
    };

    for (const bool useSync2 : {false, true}) {
        SCOPED_TRACE(useSync2 ? "vkCmdPipelineBarrier2" : "vkCmdPipelineBarrier");
        // Android releases to VK_QUEUE_FAMILY_FOREIGN_EXT, which the host maps to EXTERNAL.
        for (const uint32_t outside : {VK_QUEUE_FAMILY_EXTERNAL, VK_QUEUE_FAMILY_FOREIGN_EXT}) {
            transfer(useSync2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, outside);
            EXPECT_THAT(peer.commandBufferInfo(unboxedCmdBuf).cbExternalLayouts,
                        ::testing::ElementsAre(::testing::Pair(
                            kColorBuffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)));

            // Taken back, it is the guest's again until the next release.
            transfer(useSync2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, outside, 0);
            EXPECT_TRUE(peer.commandBufferInfo(unboxedCmdBuf).cbExternalLayouts.empty());

            transfer(useSync2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, outside);
            CommandBufferInfo info = peer.commandBufferInfo(unboxedCmdBuf);
            EXPECT_THAT(info.cbExternalLayouts,
                        ::testing::ElementsAre(::testing::Pair(
                            kColorBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)));
            info.reset();
            EXPECT_TRUE(info.cbExternalLayouts.empty());
        }

        // The copy on release leaves the memory of a shadowed image in GENERAL.
        peer.setupShadowImageBarrierScenarioForTest(
            unboxedDevice, unboxedCmdBuf, shadowedImage, linearImage, linearMem, optimalMem,
            /*markRenderedInCmdBuffer=*/true);
        peer.setupColorBufferImageForTest(unboxedDevice, unboxedCmdBuf, shadowedImage,
                                          kShadowedColorBuffer);
        image = shadowedImage;
        transfer(useSync2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_QUEUE_FAMILY_EXTERNAL);
        EXPECT_THAT(peer.commandBufferInfo(unboxedCmdBuf).cbExternalLayouts,
                    ::testing::ElementsAre(
                        ::testing::Pair(kShadowedColorBuffer, VK_IMAGE_LAYOUT_GENERAL)));
        image = plainImage;
        peer.setupColorBufferImageForTest(unboxedDevice, unboxedCmdBuf, plainImage, kColorBuffer);
    }

    delete_VkCommandBuffer(boxedCmdBuf);
}

TEST(VkDecoderGlobalStateMemoryMapRedactionTest, MapMemoryReturnsSentinelInsteadOfHostVa) {
    VkDecoderGlobalStateInternalTestPeer peer;
    constexpr VkDeviceSize kMemorySize = 256;
    alignas(16) uint8_t backing[kMemorySize] = {};
    const VkDeviceMemory mappedMemory = reinterpret_cast<VkDeviceMemory>(0xb001'0000ULL);
    const VkDeviceMemory unmappedMemory = reinterpret_cast<VkDeviceMemory>(0xb002'0000ULL);
    const VkDeviceMemory unknownMemory = reinterpret_cast<VkDeviceMemory>(0xb003'0000ULL);
    const Boxed<VkDevice> dummyDevice(VK_NULL_HANDLE);
    void* const expectedSentinel = reinterpret_cast<void*>(static_cast<uintptr_t>(1));

    peer.registerMappedMemoryForTest(mappedMemory, backing, kMemorySize);
    peer.registerMappedMemoryForTest(unmappedMemory, nullptr, kMemorySize);

    // Offset 0 returns a non-null sentinel instead of the backing host pointer.
    void* outData = nullptr;
    EXPECT_EQ(VK_SUCCESS, peer.mapMemoryForTest(dummyDevice, mappedMemory, /*offset=*/0,
                                                kMemorySize, /*flags=*/0, &outData));
    EXPECT_EQ(expectedSentinel, outData);
    EXPECT_NE(static_cast<void*>(backing), outData);

    // Non-zero offsets within [0, kMemorySize] also return the sentinel.
    outData = nullptr;
    EXPECT_EQ(VK_SUCCESS, peer.mapMemoryForTest(dummyDevice, mappedMemory, /*offset=*/64,
                                                /*size=*/64, /*flags=*/0, &outData));
    EXPECT_EQ(expectedSentinel, outData);
    EXPECT_NE(static_cast<void*>(backing + 64), outData);

    outData = nullptr;
    EXPECT_EQ(VK_SUCCESS, peer.mapMemoryForTest(dummyDevice, mappedMemory, kMemorySize,
                                                /*size=*/0, /*flags=*/0, &outData));
    EXPECT_EQ(expectedSentinel, outData);

    // Internal host pointer lookup must remain intact for host-side consumers.
    EXPECT_EQ(backing, peer.impl.getMappedHostPointer(mappedMemory));

    // Invalid inputs fail without overwriting *ppData.
    void* const untouched = reinterpret_cast<void*>(static_cast<uintptr_t>(0xdead));
    outData = untouched;
    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED,
              peer.mapMemoryForTest(dummyDevice, mappedMemory, kMemorySize + 1, /*size=*/1,
                                    /*flags=*/0, &outData));
    EXPECT_EQ(untouched, outData);

    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED,
              peer.mapMemoryForTest(dummyDevice, mappedMemory, /*offset=*/0, kMemorySize,
                                    /*flags=*/0, nullptr));
    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED,
              peer.mapMemoryForTest(dummyDevice, unmappedMemory, /*offset=*/0, kMemorySize,
                                    /*flags=*/0, &outData));
    EXPECT_EQ(untouched, outData);
    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED,
              peer.mapMemoryForTest(dummyDevice, unknownMemory, /*offset=*/0, kMemorySize,
                                    /*flags=*/0, &outData));
    EXPECT_EQ(untouched, outData);
}

TEST(VkDecoderGlobalStateMemoryMapRedactionTest, MapMemory2ReturnsSentinelInsteadOfHostVa) {
    VkDecoderGlobalStateInternalTestPeer peer;
    constexpr VkDeviceSize kMemorySize = 256;
    alignas(16) uint8_t backing[kMemorySize] = {};
    const VkDeviceMemory mappedMemory = reinterpret_cast<VkDeviceMemory>(0xb004'0000ULL);
    const Boxed<VkDevice> dummyDevice(VK_NULL_HANDLE);
    void* const expectedSentinel = reinterpret_cast<void*>(static_cast<uintptr_t>(1));

    peer.registerMappedMemoryForTest(mappedMemory, backing, kMemorySize);

    VkMemoryMapInfo mapInfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO,
        .pNext = nullptr,
        .flags = 0,
        .memory = mappedMemory,
        .offset = 32,
        .size = 64,
    };
    void* outData = nullptr;
    EXPECT_EQ(VK_SUCCESS, peer.mapMemory2ForTest(dummyDevice, &mapInfo, &outData));
    EXPECT_EQ(expectedSentinel, outData);
    EXPECT_NE(static_cast<void*>(backing + 32), outData);

    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED, peer.mapMemory2ForTest(dummyDevice, nullptr, &outData));
    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED, peer.mapMemory2ForTest(dummyDevice, &mapInfo, nullptr));

    mapInfo.offset = kMemorySize + 1;
    void* const untouched = reinterpret_cast<void*>(static_cast<uintptr_t>(0xbeef));
    outData = untouched;
    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED, peer.mapMemory2ForTest(dummyDevice, &mapInfo, &outData));
    EXPECT_EQ(untouched, outData);
}

TEST(VkDecoderGlobalStateMemoryMapRedactionTest, MapMemoryIntoAddressSpaceStripsUpperHostVaBits) {
    VkDecoderGlobalStateInternalTestPeer peer;
    peer.setGlDirectMemEnabledForTest(true);
    peer.setUseOldMemoryCleanupPathForTest(true);

    VulkanDispatch devVk = {};
    const VkDevice unboxedDevice = reinterpret_cast<VkDevice>(0xb010'0000ULL);
    const Boxed<VkDevice> boxedDevice = new_boxed_VkDevice(unboxedDevice, &devVk);

    const VkDeviceMemory alignedMem = reinterpret_cast<VkDeviceMemory>(0xb011'0000ULL);
    const VkDeviceMemory unalignedMemA = reinterpret_cast<VkDeviceMemory>(0xb012'0000ULL);
    const VkDeviceMemory unalignedMemB = reinterpret_cast<VkDeviceMemory>(0xb013'0000ULL);
    constexpr uintptr_t kBaseA = sizeof(uintptr_t) >= 8
                                     ? static_cast<uintptr_t>(0x7f12'3456'0000ULL)
                                     : static_cast<uintptr_t>(0x1234'0000ULL);
    constexpr uintptr_t kBaseB = sizeof(uintptr_t) >= 8
                                     ? static_cast<uintptr_t>(0x5555'abcd'0000ULL)
                                     : static_cast<uintptr_t>(0x5678'0000ULL);
    void* const alignedHostPtr = reinterpret_cast<void*>(kBaseA);
    void* const unalignedHostPtrA = reinterpret_cast<void*>(kBaseA + 0x240);
    void* const unalignedHostPtrB = reinterpret_cast<void*>(kBaseB + 0x240);
    peer.registerMappedMemoryForTest(alignedMem, alignedHostPtr, 4096);
    peer.registerMappedMemoryForTest(unalignedMemA, unalignedHostPtrA, 4096);
    peer.registerMappedMemoryForTest(unalignedMemB, unalignedHostPtrB, 4096);

    // Null pAddress fails safely without crashing.
    EXPECT_EQ(VK_ERROR_MEMORY_MAP_FAILED,
              peer.mapMemoryIntoAddressSpaceForTest(boxedDevice, alignedMem, nullptr));

    // Page-aligned memory returns sub-page offset 0 with all upper host VA bits stripped.
    uint64_t address = 0x2000'0000ULL;
    EXPECT_EQ(VK_SUCCESS, peer.mapMemoryIntoAddressSpaceForTest(boxedDevice, alignedMem, &address));
    EXPECT_EQ(0ULL, address);

    // Unaligned memories with different upper host VAs and the same sub-page offset return only
    // that offset relative to pageAlignedHva (no upper host VA bits leaked).
    uint64_t unalignedAddressA = 0x3000'0000ULL;
    uint64_t unalignedAddressB = 0x3100'0000ULL;
    EXPECT_EQ(VK_SUCCESS, peer.mapMemoryIntoAddressSpaceForTest(boxedDevice, unalignedMemA,
                                                                &unalignedAddressA));
    EXPECT_EQ(VK_SUCCESS, peer.mapMemoryIntoAddressSpaceForTest(boxedDevice, unalignedMemB,
                                                                &unalignedAddressB));
    EXPECT_EQ(0x240ULL, unalignedAddressA);
    EXPECT_EQ(static_cast<uint64_t>(
                  reinterpret_cast<uintptr_t>(unalignedHostPtrA) -
                  reinterpret_cast<uintptr_t>(peer.memoryPageAlignedHva(unalignedMemA))),
              unalignedAddressA);
    EXPECT_EQ(unalignedAddressA, unalignedAddressB);

    // Unknown memory returns error and leaves *pAddress untouched.
    const VkDeviceMemory unknownMem = reinterpret_cast<VkDeviceMemory>(0xb014'0000ULL);
    uint64_t unknownAddress = 0x4000'0000ULL;
    EXPECT_EQ(VK_ERROR_OUT_OF_HOST_MEMORY,
              peer.mapMemoryIntoAddressSpaceForTest(boxedDevice, unknownMem, &unknownAddress));
    EXPECT_EQ(0x4000'0000ULL, unknownAddress);

    delete_VkDevice(boxedDevice);
}

}  // namespace
}  // namespace vk
}  // namespace host
}  // namespace gfxstream
