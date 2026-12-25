// SPDX-License-Identifier: Apache-2.0
#include "gfxstream/host/capture_v4_bridge.h"

#include <atomic>
#include <chrono>
#include <mutex>

#include "gfxstream/host/capture_v4_transport.h"

namespace gfxstream::host::capture_v4_bridge {
namespace {

std::mutex g_transportMutex;
CaptureV4Transport g_transport;

std::mutex g_depthMutex;
DepthScratchSnapshot g_latestDepth{};
bool g_hasLatestDepth = false;

std::mutex g_callbackMutex;
PresentCallback g_presentCb = nullptr;
ShutdownCallback g_shutdownCb = nullptr;
void* g_callbackUserData = nullptr;

std::atomic<uint64_t> g_framesPublished{0};
std::atomic<uint64_t> g_framesSkippedNoDepth{0};
std::atomic<uint64_t> g_framesSkippedNoTransport{0};
std::atomic<uint64_t> g_framesSkippedDepthAspect{0};
std::atomic<uint64_t> g_framesSkippedBusySlots{0};
std::atomic<uint64_t> g_framesSkippedGpuError{0};

}  // namespace

uint64_t currentSteadyNs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

int startTransport(uint64_t readHandle, uint64_t writeHandle) noexcept {
    std::lock_guard<std::mutex> lock(g_transportMutex);
    return g_transport.start(readHandle, writeHandle) ? 1 : 0;
}

int transportReady() noexcept {
    return g_transport.isReady() ? 1 : 0;
}

void stopTransport() noexcept {
    {
        std::lock_guard<std::mutex> lock(g_transportMutex);
        g_transport.stop();
    }
    ShutdownCallback shutdownCb = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_callbackMutex);
        shutdownCb = g_shutdownCb;
        userData = g_callbackUserData;
    }
    if (shutdownCb) {
        shutdownCb(userData);
    }
}

bool isTransportActive() noexcept {
    return g_transport.isReady();
}

uint64_t currentSessionId() noexcept {
    return g_transport.sessionId();
}

bool publishBundle(modavd::capture_v4::Bundle& bundle, uint64_t localColorHandle,
                   uint64_t localDepthHandle, uint64_t localReadyHandle,
                   uint64_t localRetiredHandle) noexcept {
    return g_transport.publishBundle(bundle, localColorHandle, localDepthHandle, localReadyHandle,
                                     localRetiredHandle);
}

bool isSlotOccupied(uint32_t slotIndex) noexcept {
    return g_transport.isSlotOccupied(slotIndex);
}

void publishDepthScratchSnapshot(const DepthScratchSnapshot& snap) noexcept {
    std::lock_guard<std::mutex> lock(g_depthMutex);
    g_latestDepth = snap;
    g_hasLatestDepth = (snap.timelineValue != 0 && snap.width >= 320 && snap.height >= 180 &&
                        snap.depthWriteDraws > 0 && snap.sharedSemaphoreHandle != 0 &&
                        snap.sharedImageHandles[snap.scratchSlot & 1] != 0);
}

bool getLatestDepthScratchSnapshot(DepthScratchSnapshot* out) noexcept {
    if (!out) return false;
    std::lock_guard<std::mutex> lock(g_depthMutex);
    if (!g_hasLatestDepth) return false;
    *out = g_latestDepth;
    return true;
}

void invalidateDepthScratchEpoch(uint32_t scratchEpoch) noexcept {
    std::lock_guard<std::mutex> lock(g_depthMutex);
    if (g_hasLatestDepth && g_latestDepth.scratchEpoch == scratchEpoch) {
        g_latestDepth = {};
        g_hasLatestDepth = false;
    }
}

void registerProducerCallbacks(PresentCallback onPresent, ShutdownCallback onShutdown,
                               void* userData) noexcept {
    std::lock_guard<std::mutex> lock(g_callbackMutex);
    g_presentCb = onPresent;
    g_shutdownCb = onShutdown;
    g_callbackUserData = userData;
}

void unregisterProducerCallbacks(void* userData) noexcept {
    std::lock_guard<std::mutex> lock(g_callbackMutex);
    if (g_callbackUserData == userData) {
        g_presentCb = nullptr;
        g_shutdownCb = nullptr;
        g_callbackUserData = nullptr;
    }
}

void notifyPresentColorBuffer(const PresentColorRequest& req) noexcept {
    if (!isTransportActive()) {
        g_framesSkippedNoTransport.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    PresentCallback cb = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_callbackMutex);
        cb = g_presentCb;
        userData = g_callbackUserData;
    }
    if (cb) {
        cb(req, userData);
    }
}

void recordPublished() noexcept { g_framesPublished.fetch_add(1, std::memory_order_relaxed); }
void recordSkippedNoDepth() noexcept {
    g_framesSkippedNoDepth.fetch_add(1, std::memory_order_relaxed);
}
void recordSkippedNoTransport() noexcept {
    g_framesSkippedNoTransport.fetch_add(1, std::memory_order_relaxed);
}
void recordSkippedDepthAspect() noexcept {
    g_framesSkippedDepthAspect.fetch_add(1, std::memory_order_relaxed);
}
void recordSkippedBusySlots() noexcept {
    g_framesSkippedBusySlots.fetch_add(1, std::memory_order_relaxed);
}
void recordSkippedGpuError() noexcept {
    g_framesSkippedGpuError.fetch_add(1, std::memory_order_relaxed);
}

DiagnosticsSnapshot getDiagnosticsSnapshot() noexcept {
    DiagnosticsSnapshot s{};
    s.framesPublished = g_framesPublished.load(std::memory_order_relaxed);
    s.framesSkippedNoDepth = g_framesSkippedNoDepth.load(std::memory_order_relaxed);
    s.framesSkippedNoTransport = g_framesSkippedNoTransport.load(std::memory_order_relaxed);
    s.framesSkippedDepthAspect = g_framesSkippedDepthAspect.load(std::memory_order_relaxed);
    s.framesSkippedBusySlots = g_framesSkippedBusySlots.load(std::memory_order_relaxed);
    s.framesSkippedGpuError = g_framesSkippedGpuError.load(std::memory_order_relaxed);
    return s;
}

}  // namespace gfxstream::host::capture_v4_bridge
