// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>

#include "gfxstream/host/capture-v4-wire.h"
#include "gfxstream/host/capture_v4_bridge.h"

namespace gfxstream::host::vk {

class VkEmulation;

class CaptureV4Producer {
   public:
    explicit CaptureV4Producer(VkEmulation& emulation) noexcept;
    ~CaptureV4Producer() noexcept;

    CaptureV4Producer(const CaptureV4Producer&) = delete;
    CaptureV4Producer& operator=(const CaptureV4Producer&) = delete;

    bool init() noexcept;
    void teardown() noexcept;

    void onPresent(const capture_v4_bridge::PresentColorRequest& req) noexcept;

   private:
    static void onPresentStatic(const capture_v4_bridge::PresentColorRequest& req,
                                void* userData) noexcept;
    static void onShutdownStatic(void* userData) noexcept;

#ifdef _WIN32
    struct Impl;
    std::unique_ptr<Impl> mImpl;
#endif
    VkEmulation& mEmulation;
    std::mutex mMutex;
    bool mInitialized = false;
    bool mTornDown = false;
    // Creating the D3D12 device can fail for a moment, e.g. during a driver reset.
    uint32_t mInitFailures = 0;
    uint64_t mRetryInitAtNs = 0;
};

}  // namespace gfxstream::host::vk
