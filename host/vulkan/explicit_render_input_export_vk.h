// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "gfxstream/host/explicit_render_input_export.h"
#include <vulkan/vulkan.h>
namespace gfxstream::host {
struct RenderInputCopyContext {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family=VK_QUEUE_FAMILY_IGNORED;
    PFN_vkGetInstanceProcAddr getInstanceProcAddr{};
    bool memoryWin32=false,semaphoreWin32=false,timeline=false;
};
struct RenderInputCopySource {
    struct Image { VkImage image{}; VkFormat format{}; VkImageLayout layout{}; };
    modavd::frame_inputs::FrameMetadata metadata{};
    std::array<Image,modavd::frame_inputs::kRoles> images{};
    VkSemaphore ready{},retired{};
    uint64_t readyValue=0,retiredValue=0;
    uint64_t boxedDevice=0,boxedQueue=0,boxedPresentImage=0;
    // Registry must keep original images, bound allocations, timelines and
    // device alive until copy completion. Never construct this from guest bytes.
    std::shared_ptr<const void> sourcePin;
};
#if defined(_WIN32)
class RenderInputExportSession;
class RenderInputCopy {
public:
    virtual ~RenderInputCopy()=default;
    virtual bool complete() const noexcept=0;
    virtual std::shared_ptr<const ProductionFrameLease> lease() const noexcept=0;
};
// Caller holds the real queue lock, and has proven the exact ready value
// was already submitted for signaling on this same physical queue. The copy
// waits on that timeline for GPU visibility.
// Retain the returned object through completion or device teardown.
std::unique_ptr<RenderInputCopy> submitRenderInputCopy(
    const RenderInputCopyContext&, const RenderInputCopySource&,
    std::shared_ptr<RenderInputExportSession>& session) noexcept;
#endif
}
