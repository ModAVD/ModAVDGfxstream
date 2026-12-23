// Copyright 2025 The Android Open Source Project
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

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <utility>

#include "gfxstream/StreamMemoryPolicy.h"

namespace gfxstream::base {

enum class StreamMemoryClass : size_t { ReadBuffer, VulkanPool, CommandPool, OtherPool, VkMemory, Count };

class StreamMemoryCounter {
public:
    void add(uint64_t bytes, bool large = false) {
        mBytes.fetch_add(bytes, std::memory_order_relaxed);
        mAllocs.fetch_add(1, std::memory_order_relaxed);
        if (large) mLargeAllocs.fetch_add(1, std::memory_order_relaxed);
    }
    void remove(uint64_t bytes) { mBytes.fetch_sub(bytes, std::memory_order_relaxed); }
    uint64_t bytes() const { return mBytes.load(std::memory_order_relaxed); }
    uint64_t allocations() const { return mAllocs.load(std::memory_order_relaxed); }
    uint64_t largeAllocations() const { return mLargeAllocs.load(std::memory_order_relaxed); }

private:
    std::atomic<uint64_t> mBytes{0};
    std::atomic<uint64_t> mAllocs{0};
    std::atomic<uint64_t> mLargeAllocs{0};
};

class StreamMemoryStats {
public:
    using Clock = LargeStreamBurst::Clock;

    StreamMemoryCounter& counter(StreamMemoryClass kind) {
        return mCounters[static_cast<size_t>(kind)];
    }

    bool claimReport(Clock::time_point now) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
        auto next = mNext.load(std::memory_order_relaxed);
        return ms.count() >= next && mNext.compare_exchange_strong(
            next, (ms + std::chrono::minutes(1)).count(), std::memory_order_relaxed);
    }

private:
    std::array<StreamMemoryCounter, static_cast<size_t>(StreamMemoryClass::Count)> mCounters;
    std::atomic<int64_t> mNext{std::numeric_limits<int64_t>::min()};
};

inline StreamMemoryStats* enabledStreamMemoryStats() {
    static const bool enabled = streamMemoryOption("ANDROID_EMU_GFX_MEM_STATS");
    if (!enabled) return nullptr;
    static StreamMemoryStats stats;
    return &stats;
}

inline StreamMemoryCounter* streamMemoryCounter(StreamMemoryClass kind) {
    auto* stats = enabledStreamMemoryStats();
    return stats ? &stats->counter(kind) : nullptr;
}

// Move the accounting with owned Vulkan memory, including device-wide cleanup.
class StreamMemoryTicket {
public:
    StreamMemoryTicket() = default;
    StreamMemoryTicket(StreamMemoryCounter* counter, uint64_t bytes)
        : mCounter(counter), mBytes(bytes) {
        if (mCounter) mCounter->add(mBytes);
    }
    StreamMemoryTicket(StreamMemoryTicket&& other) noexcept { *this = std::move(other); }
    StreamMemoryTicket& operator=(StreamMemoryTicket&& other) noexcept {
        if (this != &other) {
            if (mCounter) mCounter->remove(mBytes);
            mCounter = std::exchange(other.mCounter, nullptr);
            mBytes = other.mBytes;
        }
        return *this;
    }
    ~StreamMemoryTicket() {
        if (mCounter) mCounter->remove(mBytes);
    }

private:
    StreamMemoryCounter* mCounter = nullptr;
    uint64_t mBytes = 0;
};

}  // namespace gfxstream::base
