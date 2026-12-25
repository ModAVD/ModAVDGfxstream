// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>

#include "gfxstream/host/capture-v4-wire.h"

namespace gfxstream::host::capture_v4_bridge {

struct DepthScratchSnapshot {
    uint64_t luid = 0;
    uint32_t scratchEpoch = 0;
    uint32_t scratchSlot = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depthWriteDraws = 0;
    uint32_t depthConvention = 0;  // modavd::capture_v4::DepthConvention
    bool depthClearObserved = false;
    uint64_t timelineValue = 0;
    uint64_t steadyTimestampNs = 0;
    uint64_t deviceGeneration = 0;
    uint64_t queueGeneration = 0;
    uint64_t submitSerial = 0;
    uint64_t commandBufferGeneration = 0;
    uint64_t recordingGeneration = 0;
    uint64_t depthImageGeneration = 0;
    uint64_t sharedImageHandles[2] = {0, 0};
    uint64_t sharedSemaphoreHandle = 0;
};

struct PresentColorRequest {
    uint32_t cbHandle = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t zRotDeg = 0;
    bool isGlSource = false;
    bool glBgraOrder = false;
    const uint8_t* glPixels = nullptr;
    size_t glPixelsBytes = 0;
    uint64_t anbImageGeneration = 0;
    uint64_t anbContentGeneration = 0;
    uint64_t postSerial = 0;
};

struct DiagnosticsSnapshot {
    uint64_t framesPublished = 0;
    uint64_t framesSkippedNoDepth = 0;
    uint64_t framesSkippedNoTransport = 0;
    uint64_t framesSkippedDepthAspect = 0;
    uint64_t framesSkippedBusySlots = 0;
    uint64_t framesSkippedGpuError = 0;
};

uint64_t currentSteadyNs() noexcept;

int startTransport(uint64_t readHandle, uint64_t writeHandle) noexcept;
int transportReady() noexcept;
void stopTransport() noexcept;
bool isTransportActive() noexcept;
uint64_t currentSessionId() noexcept;

bool publishBundle(modavd::capture_v4::Bundle& bundle, uint64_t localColorHandle,
                   uint64_t localDepthHandle, uint64_t localReadyHandle,
                   uint64_t localRetiredHandle) noexcept;
bool isSlotOccupied(uint32_t slotIndex) noexcept;

void publishDepthScratchSnapshot(const DepthScratchSnapshot& snap) noexcept;
bool getLatestDepthScratchSnapshot(DepthScratchSnapshot* out) noexcept;
void invalidateDepthScratchEpoch(uint32_t scratchEpoch) noexcept;

using PresentCallback = void (*)(const PresentColorRequest& req, void* userData) noexcept;
using ShutdownCallback = void (*)(void* userData) noexcept;

void registerProducerCallbacks(PresentCallback onPresent, ShutdownCallback onShutdown,
                               void* userData) noexcept;
void unregisterProducerCallbacks(void* userData) noexcept;
void notifyPresentColorBuffer(const PresentColorRequest& req) noexcept;

void recordPublished() noexcept;
void recordSkippedNoDepth() noexcept;
void recordSkippedNoTransport() noexcept;
void recordSkippedDepthAspect() noexcept;
void recordSkippedBusySlots() noexcept;
void recordSkippedGpuError() noexcept;
DiagnosticsSnapshot getDiagnosticsSnapshot() noexcept;

}  // namespace gfxstream::host::capture_v4_bridge
