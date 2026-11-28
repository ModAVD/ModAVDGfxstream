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

#include <cstdint>
#include <cstring>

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

// ModAVD/ModAVD#254: allocations over the threshold get their own malloc and
// do not grow the storage of the next generation.
constexpr size_t kMiB = 1024 * 1024;

TEST(BumpPool, LargeAllocDoesNotGrowStorage) {
    BumpPool pool(64, 8 * kMiB);
    void* small = pool.alloc(8);
    ASSERT_NE(small, nullptr);
    void* large = pool.alloc(20 * kMiB);
    ASSERT_NE(large, nullptr);
    std::memset(large, 0x5A, 20 * kMiB);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), 64u);
    // The next generation bumps from the same storage again.
    EXPECT_EQ(pool.alloc(8), small);
}

TEST(BumpPool, LargeAllocsLiveUntilFreeAll) {
    BumpPool pool(64, 1 * kMiB);
    uint8_t* a = static_cast<uint8_t*>(pool.alloc(2 * kMiB));
    uint8_t* b = static_cast<uint8_t*>(pool.alloc(100));       // fallback (over 64)
    uint8_t* c = static_cast<uint8_t*>(pool.alloc(3 * kMiB + 1));
    uint8_t* d = static_cast<uint8_t*>(pool.alloc(16));
    ASSERT_TRUE(a && b && c && d);
    std::memset(a, 1, 2 * kMiB);
    std::memset(b, 2, 100);
    std::memset(c, 3, 3 * kMiB + 1);
    std::memset(d, 4, 16);
    EXPECT_EQ(a[2 * kMiB - 1], 1);
    EXPECT_EQ(b[99], 2);
    EXPECT_EQ(c[3 * kMiB], 3);
    EXPECT_EQ(d[15], 4);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(c) % sizeof(uint64_t), 0u);
    pool.freeAll();
}

// Only the small allocations of a generation decide the next storage size.
TEST(BumpPool, MixedGenerationOnlySmallPartCounts) {
    BumpPool pool(64, 8 * kMiB);
    ASSERT_NE(pool.alloc(2048), nullptr);
    ASSERT_NE(pool.alloc(20 * kMiB), nullptr);
    ASSERT_NE(pool.alloc(2048), nullptr);
    ASSERT_NE(pool.alloc(2048), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), 2u * 3 * 2048);
}

// At the threshold it is still a pool allocation (fallback, counted).
TEST(BumpPool, AllocAtThresholdStaysInPool) {
    BumpPool pool(64, 1 * kMiB);
    ASSERT_NE(pool.alloc(1 * kMiB), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), 2 * kMiB);
}

// Threshold 0 (ANDROID_EMU_BUMPPOOL_KEEP_LARGE=1) is the old behaviour.
TEST(BumpPool, ThresholdZeroIsOldBehaviour) {
    BumpPool pool(64, 0);
    ASSERT_NE(pool.alloc(20 * kMiB), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.storageBytes(), 40 * kMiB);
}

TEST(BumpPool, DefaultThreshold) {
    const char* keep = getenv("ANDROID_EMU_BUMPPOOL_KEEP_LARGE");
    const bool keepLarge = keep && std::strcmp(keep, "1") == 0;
    BumpPool pool;
    EXPECT_EQ(pool.largeAllocThreshold(), keepLarge ? 0u : BumpPool::kDefaultLargeAllocThreshold);
}

// The per-generation counts the statistics read before freeAll().
TEST(BumpPool, LargeAllocCountsPerGeneration) {
    BumpPool pool(64, 1 * kMiB);
    EXPECT_EQ(pool.largeAllocsThisGeneration(), 0u);
    ASSERT_NE(pool.alloc(2 * kMiB + 3), nullptr);
    ASSERT_NE(pool.alloc(100), nullptr);
    ASSERT_NE(pool.alloc(5 * kMiB), nullptr);
    EXPECT_EQ(pool.largeAllocsThisGeneration(), 2u);
    EXPECT_EQ(pool.largeBytesThisGeneration(), 2 * kMiB + 8 + 5 * kMiB);
    pool.freeAll();
    EXPECT_EQ(pool.largeAllocsThisGeneration(), 0u);
    EXPECT_EQ(pool.largeBytesThisGeneration(), 0u);
}

}  // namespace base
}  // namespace gfxstream
