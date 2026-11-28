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

// The hold for large allocations that keep coming (review P2-1), with a fake
// clock.
uint64_t gFakeNowUs = 0;
uint64_t FakeNowUs() { return gFakeNowUs; }

// A single generation with large allocations is freed by the next freeAll(),
// as before (several in one generation count as one).
TEST(BumpPool, SingleLargeAllocIsNotKept) {
    gFakeNowUs = 1000;
    BumpPool pool(64, 1 * kMiB, FakeNowUs);
    ASSERT_NE(pool.alloc(20 * kMiB), nullptr);
    ASSERT_NE(pool.alloc(2 * kMiB), nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), 0u);
    EXPECT_EQ(pool.heldBytes(), 64u);
}

// Large allocations every "frame": from the second one on the block is kept
// and reused, also across generations without a large allocation, and freed
// once there has been none for the hold time.
TEST(BumpPool, RepeatedLargeAllocsReuseOneBlock) {
    for (uint64_t usPerGeneration : {uint64_t(100), uint64_t(75000)}) {
        SCOPED_TRACE(usPerGeneration);
        gFakeNowUs = 1000;
        BumpPool pool(64, 1 * kMiB, FakeNowUs);
        void* kept = nullptr;
        for (int frame = 0; frame < 20; ++frame) {
            SCOPED_TRACE(frame);
            uint8_t* p = static_cast<uint8_t*>(pool.alloc(10 * kMiB + 3));
            ASSERT_NE(p, nullptr);
            std::memset(p, frame, 10 * kMiB + 3);
            if (frame >= 2) EXPECT_EQ(p, kept);
            pool.freeAll();
            gFakeNowUs += usPerGeneration;
            if (frame >= 1) {
                EXPECT_EQ(pool.spareBytes(), 10 * kMiB + 8);
                kept = p;
            } else {
                EXPECT_EQ(pool.spareBytes(), 0u);
            }
            // Small generations in between keep it.
            for (int i = 0; i < 20; ++i) {
                ASSERT_NE(pool.alloc(16), nullptr);
                pool.freeAll();
                gFakeNowUs += usPerGeneration;
            }
            if (frame >= 1) EXPECT_EQ(pool.spareBytes(), 10 * kMiB + 8);
        }
        EXPECT_EQ(pool.heldBytes(), 64 + 10 * kMiB + 8);
        gFakeNowUs += BumpPool::kLargeHoldUs;
        pool.freeAll();
        EXPECT_EQ(pool.spareBytes(), 0u);
        EXPECT_EQ(pool.heldBytes(), 64u);
    }
}

// Large allocations further apart than the hold time are not kept.
TEST(BumpPool, LargeAllocsFarApartAreNotKept) {
    gFakeNowUs = 1000;
    BumpPool pool(64, 1 * kMiB, FakeNowUs);
    for (int i = 0; i < 5; ++i) {
        ASSERT_NE(pool.alloc(10 * kMiB), nullptr);
        pool.freeAll();
        EXPECT_EQ(pool.spareBytes(), 0u);
        gFakeNowUs += BumpPool::kLargeHoldUs;
    }
}

// The kept block is reused only by an allocation it fits and is at most twice
// as big as; otherwise the new block replaces it.
TEST(BumpPool, KeptBlockReusedOnlyWhenItFits) {
    gFakeNowUs = 1000;
    BumpPool pool(64, 1 * kMiB, FakeNowUs);
    ASSERT_NE(pool.alloc(40 * kMiB), nullptr);
    pool.freeAll();
    void* big = pool.alloc(40 * kMiB);
    ASSERT_NE(big, nullptr);
    pool.freeAll();
    ASSERT_EQ(pool.spareBytes(), 40 * kMiB);
    // Half of it is still reused.
    EXPECT_EQ(pool.alloc(20 * kMiB), big);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), 40 * kMiB);
    // Much smaller: a block of its own, which is kept instead.
    void* small = pool.alloc(9 * kMiB);
    ASSERT_NE(small, nullptr);
    EXPECT_NE(small, big);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), 9 * kMiB);
    // Bigger than the kept block: a new one, kept instead.
    void* bigger = pool.alloc(12 * kMiB);
    ASSERT_NE(bigger, nullptr);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), 12 * kMiB);
    EXPECT_EQ(pool.alloc(12 * kMiB), bigger);
    pool.freeAll();
}

// Several large allocations in one generation: all stay valid until
// freeAll(), the last one is kept.
TEST(BumpPool, SeveralLargeAllocsInOneGenerationWhileHolding) {
    gFakeNowUs = 1000;
    BumpPool pool(64, 1 * kMiB, FakeNowUs);
    ASSERT_NE(pool.alloc(4 * kMiB), nullptr);
    pool.freeAll();
    uint8_t* a = static_cast<uint8_t*>(pool.alloc(4 * kMiB));
    uint8_t* b = static_cast<uint8_t*>(pool.alloc(3 * kMiB));
    ASSERT_TRUE(a && b);
    std::memset(a, 1, 4 * kMiB);
    std::memset(b, 2, 3 * kMiB);
    pool.freeAll();
    EXPECT_EQ(pool.spareBytes(), 3 * kMiB);
    // The kept 3 MiB block serves the first 3 MiB allocation only.
    uint8_t* c = static_cast<uint8_t*>(pool.alloc(3 * kMiB));
    uint8_t* d = static_cast<uint8_t*>(pool.alloc(3 * kMiB));
    EXPECT_EQ(c, b);
    ASSERT_NE(d, nullptr);
    EXPECT_NE(d, c);
    std::memset(c, 3, 3 * kMiB);
    std::memset(d, 4, 3 * kMiB);
    EXPECT_EQ(c[3 * kMiB - 1], 3);
    pool.freeAll();
}

// Threshold 0: no large path, nothing kept.
TEST(BumpPool, ThresholdZeroKeepsNothing) {
    gFakeNowUs = 1000;
    BumpPool pool(64, 0, FakeNowUs);
    for (int i = 0; i < 3; ++i) {
        ASSERT_NE(pool.alloc(20 * kMiB), nullptr);
        pool.freeAll();
        EXPECT_EQ(pool.spareBytes(), 0u);
    }
    EXPECT_EQ(pool.storageBytes(), 40 * kMiB);
}

}  // namespace base
}  // namespace gfxstream
