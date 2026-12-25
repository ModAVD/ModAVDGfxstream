// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

#include "gfxstream/host/capture-v4-wire.h"

namespace gfxstream::host::capture_v4_bridge {

class CaptureV4Transport {
   public:
    CaptureV4Transport() noexcept = default;
    ~CaptureV4Transport() noexcept;

    CaptureV4Transport(const CaptureV4Transport&) = delete;
    CaptureV4Transport& operator=(const CaptureV4Transport&) = delete;

    bool start(uint64_t readHandle, uint64_t writeHandle) noexcept;
    void stop() noexcept;

    bool isReady() const noexcept { return active_.load(std::memory_order_acquire); }
    uint64_t sessionId() const noexcept { return admittedSession_.load(std::memory_order_acquire); }
    bool isSlotOccupied(uint32_t slotIndex) const noexcept;

    bool publishBundle(modavd::capture_v4::Bundle& bundle, uint64_t localColorHandle,
                       uint64_t localDepthHandle, uint64_t localReadyHandle,
                       uint64_t localRetiredHandle) noexcept;

   private:
    struct Flight {
        bool occupied = false;
        modavd::capture_v4::Token token{};
        modavd::capture_v4::Id retiredObject{};
        uint64_t retiredValue = 0;
    };

#ifdef _WIN32
    static unsigned long __stdcall workerProc(void* opaque) noexcept;
    void runWorker() noexcept;
    bool performHandshake(void* selfProcess) noexcept;
    bool writeAll(const uint8_t* data, uint32_t len) noexcept;
    bool readExact(uint8_t* dst, uint32_t len) noexcept;
    bool pumpAcks() noexcept;
    bool receiverAlive() const noexcept;
    void closeHandlesLocked() noexcept;
#endif

    void* readPipe_ = nullptr;
    void* writePipe_ = nullptr;
    void* receiverProcess_ = nullptr;
    void* workerThread_ = nullptr;

    std::atomic<bool> stopping_{false};
    std::atomic<bool> active_{false};
    std::atomic<uint64_t> admittedSession_{0};

    mutable std::mutex mutex_;
    std::mutex ledgerStorageMutex_;
    alignas(modavd::capture_v4::Ledger) uint8_t ledgerStorage_[sizeof(modavd::capture_v4::Ledger)]{};
    modavd::capture_v4::Ledger* ledger_ = nullptr;
    std::array<Flight, modavd::capture_v4::kMaxPendingBundles> flights_{};
    uint64_t nextCaptureSeq_ = 1;
    std::array<uint8_t, modavd::capture_v4::kAckBytes> ackBuf_{};
    uint32_t ackOffset_ = 0;
};

}  // namespace gfxstream::host::capture_v4_bridge
