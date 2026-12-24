// SPDX-License-Identifier: Apache-2.0
#pragma once
// Host-only Vulkan sender for explicit self-owned fixture. No Streamline,
// guest memory enumeration, external process search, named share lookup,
// or implicit injection. Ext flags must reflect actual host-device creation.
#include "owned-qa-native-contract.h"
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include <vulkan/vulkan.h>
#include <optional>
#include <memory>
namespace modavd::qa {
struct OwnedQaHostVkContext {
 VkInstance instance=VK_NULL_HANDLE;
 VkPhysicalDevice physical=VK_NULL_HANDLE;
 VkDevice device=VK_NULL_HANDLE;
 VkQueue queue=VK_NULL_HANDLE;
 uint32_t family=VK_QUEUE_FAMILY_IGNORED;
 PFN_vkGetInstanceProcAddr getInstanceProcAddr=nullptr;
 // These flags are held by the authorized host device creation path, NOT
 // inferred from a supported-extension list, which is insufficient.
 bool externalMemoryWin32Enabled=false,externalSemaphoreWin32Enabled=false;
};
struct OwnedQaVkImage {
 OwnedQaRole role{};
 VkImage image=VK_NULL_HANDLE;
 VkFormat format=VK_FORMAT_UNDEFINED;
 VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
 VkExtent2D extent{};
 VkImageUsageFlags usage=0;
 uint32_t family=VK_QUEUE_FAMILY_IGNORED;
};
struct OwnedQaVkFrame {
 OwnedQaFrameInfo info{};
 VkDevice device=VK_NULL_HANDLE;
 VkQueue queue=VK_NULL_HANDLE;
 VkFence sourceComplete=VK_NULL_HANDLE; // real host producer fence for these attachments
 std::array<OwnedQaVkImage,5> images{};
};
class OwnedQaVkSender {
public:
 OwnedQaVkSender();
 ~OwnedQaVkSender();
 // Must be called only by explicitly authorized fixture renderer. Context
 // owns all Vk instance/device/queue lifetimes; sender never destroys them.
 void open(const OwnedQaHostVkContext&);
 // Caller holds the existing queue's host synchronization lock. Source
 // textures remain alive until ready(id) and are restored to original layouts.
 // False = NOT SUBMITTED (source fence incomplete, slot busy); do not block
 // the emulation queue on an unresponsive external consumer.
 bool submit(const OwnedQaVkFrame&);
 // No wait. Packet only after Vulkan's imported D3D12 ready fence completed.
 // Returns local-process NT handles, NOT serialized source process HANDLEs.
 std::optional<OwnedQaFrame> poll(uint64_t frameId);
 // Source safe for destruction after ready; slot reuse requires consumer retired.
 bool ready(uint64_t frameId)const;
 // QA-only bounded proof before host permits the source attachment lifetime to end.
 bool waitReady(uint64_t frameId,uint32_t timeoutMs);
 LUID adapterLuid()const;
 bool retired(uint64_t frameId)const;
 // False if any GPU or published cross-process lease is still outstanding.
 // Caller must preserve host VkDevice lifetime and retry after retirement.
 bool close()noexcept;
private:
 struct Impl;std::unique_ptr<Impl> impl;
};
}
