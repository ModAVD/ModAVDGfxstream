// Copyright 2026 The Android Open Source Project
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

#include "gfxstream/BumpPool.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>

namespace gfxstream {
namespace base {

TEST(BumpPool, Basic) {
    BumpPool pool(64);

    void* p1 = pool.alloc(1);
    ASSERT_NE(p1, nullptr);

    void* p2 = pool.alloc(8);
    ASSERT_NE(p2, nullptr);
    EXPECT_EQ(static_cast<uint8_t*>(p2), static_cast<uint8_t*>(p1) + sizeof(uint64_t));

    pool.freeAll();

    void* p3 = pool.alloc(8);
    EXPECT_EQ(p3, p1);
}

TEST(BumpPool, FallbackAndResize) {
    BumpPool pool(64);

    void* p1 = pool.alloc(128);
    ASSERT_NE(p1, nullptr);
    std::memset(p1, 0xAB, 128);

    pool.freeAll();

    void* p2 = pool.alloc(128);
    ASSERT_NE(p2, nullptr);
    void* p3 = pool.alloc(8);
    ASSERT_NE(p3, nullptr);
    EXPECT_EQ(static_cast<uint8_t*>(p3), static_cast<uint8_t*>(p2) + 128);
}

TEST(BumpPool, OverflowReturnsNullptr) {
    BumpPool pool(4096);

    for (size_t offset = 0; offset < sizeof(uint64_t) - 1; ++offset) {
        EXPECT_EQ(pool.alloc(SIZE_MAX - offset), nullptr);
    }

    // Verify pool state remains intact after rejected overflow allocations.
    void* p1 = pool.alloc(8);
    ASSERT_NE(p1, nullptr);

    for (size_t offset = 0; offset < sizeof(uint64_t) - 1; ++offset) {
        EXPECT_EQ(pool.alloc(SIZE_MAX - offset), nullptr);
    }

    void* p2 = pool.alloc(8);
    ASSERT_NE(p2, nullptr);
    EXPECT_EQ(static_cast<uint8_t*>(p2), static_cast<uint8_t*>(p1) + sizeof(uint64_t));
}

namespace {
using Burst = BumpPool::Burst;
constexpr size_t kBig = Burst::kLarge + 4096;
thread_local Burst::Clock::time_point testTime{};
thread_local bool failAlloc = false;
thread_local int allocCalls = 0;

Burst::Clock::time_point now() { return testTime; }
void* allocate(size_t size) {
    ++allocCalls;
    return failAlloc ? nullptr : std::malloc(size);
}
}  // namespace

TEST(BumpPool, LargeScratchDoesNotPromoteAndMixedPointersSurviveTheGeneration) {
    BumpPool pool(64, false, now, allocate);
    auto* a = static_cast<uint8_t*>(pool.alloc(20));
    auto* b = static_cast<uint8_t*>(pool.alloc(kBig));
    auto* c = static_cast<uint8_t*>(pool.alloc(128));
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(b) % sizeof(uint64_t), size_t{0});
    a[19] = 17;
    b[kBig - 1] = 21;
    c[127] = 23;
    EXPECT_EQ(a[19], 17);
    EXPECT_EQ(b[kBig - 1], 21);
    EXPECT_EQ(c[127], 23);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), size_t{304});
    EXPECT_EQ(pool.spareBytes(), size_t{0});
}

TEST(BumpPool, ReusesOnlyOneDedicatedBlockUntilBurstExpires) {
    testTime = {};
    BumpPool pool(64, false, now, allocate);
    ASSERT_NE(pool.alloc(kBig), nullptr);
    ASSERT_NE(pool.alloc(kBig + 32), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), size_t{0});
    testTime += std::chrono::milliseconds(10);
    auto* expected = pool.alloc(kBig);
    ASSERT_NE(expected, nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), kBig);
    const auto calls = allocCalls;
    for (int i = 0; i < 5; ++i) {
        EXPECT_NE(pool.alloc(16), nullptr);
        pool.freeAll();
        EXPECT_EQ(pool.alloc(kBig), expected);
        pool.freeAll();
    }
    EXPECT_EQ(allocCalls, calls);
    testTime += Burst::kHold;
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), size_t{0});
    EXPECT_EQ(pool.storageBytes(), size_t{64});
}

TEST(BumpPool, FailedFallbackAndPromotionLeaveOldArenaAvailable) {
    BumpPool pool(64, false, now, allocate);
    auto* before = pool.alloc(8);
    ASSERT_NE(before, nullptr);
    failAlloc = true;
    auto* dedicated = pool.alloc(kBig);
    auto* fallback = pool.alloc(128);
    failAlloc = false;
    EXPECT_EQ(dedicated, nullptr);
    EXPECT_EQ(fallback, nullptr);
    ASSERT_NE(pool.alloc(128), nullptr);
    failAlloc = true;
    pool.freeAll();
    failAlloc = false;
    EXPECT_EQ(pool.storageBytes(), size_t{64});
    EXPECT_EQ(pool.alloc(8), before);
    ASSERT_NE(pool.alloc(128), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), size_t{272});
}

TEST(BumpPool, KeepModePromotesLargeScratchAsBefore) {
    BumpPool pool(64, true, now, allocate);
    ASSERT_NE(pool.alloc(kBig), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), 2 * kBig);
    EXPECT_EQ(pool.spareBytes(), size_t{0});
}

TEST(BumpPool, IndependentPoolsDestroyLiveBlocksOnSeveralThreadsWithoutAllocating) {
    std::atomic<int> done{};
    auto run = [&] {
        const auto initial = allocCalls;
        {
            BumpPool pool(64, false, now, allocate);
            if (!pool.alloc(128) || !pool.alloc(kBig)) return;
        }
        // One small arena and two blocks; destructor must not promote the arena.
        if (allocCalls == initial + 3) ++done;
    };
    std::thread a(run), b(run), c(run);
    a.join();
    b.join();
    c.join();
    EXPECT_EQ(done.load(), 3);
}

TEST(ModavdStreamMemory, CountsDirectCommandPoolBoundariesAndDestruction) {
    testTime = {};
    StreamMemoryStats stats;
    auto& cmd = stats.counter(StreamMemoryClass::CommandPool);
    auto& vk = stats.counter(StreamMemoryClass::VulkanPool);
    {
        BumpPool commands(64, false, now, allocate, &cmd);
        BumpPool decoding(128, false, now, allocate, &vk);
        EXPECT_EQ(cmd.bytes(), uint64_t{64});
        EXPECT_EQ(vk.bytes(), uint64_t{128});
        ASSERT_NE(commands.alloc(kBig), nullptr);
        EXPECT_GT(cmd.bytes(), kBig);
        // Same direct freeAll used by the generated command-buffer subdecoder.
        commands.freeAll();
        EXPECT_EQ(cmd.bytes(), uint64_t{64});
        ASSERT_NE(commands.alloc(kBig), nullptr);
        commands.freeAll();
        const auto held = cmd.bytes();
        EXPECT_GT(held, kBig);
        const auto allocs = cmd.largeAllocations();
        ASSERT_NE(commands.alloc(kBig), nullptr);
        commands.freeAll();
        EXPECT_EQ(cmd.bytes(), held);
        EXPECT_EQ(cmd.largeAllocations(), allocs);
        testTime += Burst::kHold;
        commands.freeAll();
        EXPECT_EQ(cmd.bytes(), uint64_t{64});
        EXPECT_EQ(vk.bytes(), uint64_t{128});
    }
    EXPECT_EQ(cmd.bytes(), uint64_t{0});
    EXPECT_EQ(vk.bytes(), uint64_t{0});
}

TEST(ModavdStreamMemory, ConcurrentPoolsAndReportCadence) {
    StreamMemoryStats stats;
    auto& counter = stats.counter(StreamMemoryClass::CommandPool);
    std::atomic<int> reports{0};
    std::atomic<int> ready{0};
    auto run = [&] {
        BumpPool pool(64, false, now, allocate, &counter);
        if (pool.alloc(128)) ++ready;
        if (stats.claimReport({})) ++reports;
    };
    std::thread a(run), b(run), c(run);
    a.join();
    b.join();
    c.join();
    EXPECT_EQ(ready.load(), 3);
    EXPECT_EQ(counter.bytes(), uint64_t{0});
    EXPECT_EQ(reports.load(), 1);
    EXPECT_FALSE(stats.claimReport(StreamMemoryStats::Clock::time_point{} + std::chrono::seconds(59)));
    EXPECT_TRUE(stats.claimReport(StreamMemoryStats::Clock::time_point{} + std::chrono::minutes(1)));
    EXPECT_FALSE(stats.claimReport(StreamMemoryStats::Clock::time_point{} + std::chrono::minutes(1)));
}

TEST(ModavdStreamMemory, VulkanMemoryAccountingFollowsMovedOwnership) {
    StreamMemoryStats stats;
    auto& vk = stats.counter(StreamMemoryClass::VkMemory);
    {
        StreamMemoryTicket first(&vk, 1024);
        StreamMemoryTicket second(&vk, 2048);
        EXPECT_EQ(vk.bytes(), uint64_t{3072});
        second = std::move(first);
        EXPECT_EQ(vk.bytes(), uint64_t{1024});
        StreamMemoryTicket extracted(std::move(second));
        EXPECT_EQ(vk.bytes(), uint64_t{1024});
    }
    EXPECT_EQ(vk.bytes(), uint64_t{0});
}

}  // namespace base
}  // namespace gfxstream
