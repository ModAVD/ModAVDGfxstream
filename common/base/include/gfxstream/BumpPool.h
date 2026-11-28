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

#include "gfxstream/AlignedBuf.h"
#include "gfxstream/Allocator.h"
#include "gfxstream/system/System.h"

#include <vector>
#include <unordered_set>

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

namespace gfxstream {
namespace base {

// Class to make it easier to set up memory regions where it is fast
// to allocate buffers AND we don't care about freeing individual pieces,
// BUT it's necessary to preserve previous pointer values in between the first
// alloc() after a freeAll(), and the freeAll() itself, allowing some sloppy use of
// malloc in the first pass while we find out how much data was needed.
//
// MAS local (ModAVD/ModAVD#254): an allocation over |largeAllocThreshold|
// bytes gets a malloc of its own, freed by the next freeAll(), and does not
// count toward the size of the storage for the next generation. Before, one
// 123 MB vkCreatePipelineCache initial data blob left 246 MB of storage
// behind in the decoder's stream for the life of the render thread.
// Large allocations that keep coming (a generation with one within
// kLargeHoldUs of the previous such generation) keep one block, the last one,
// for reuse by the next large allocation it fits (if it is not more than
// twice as big); the block is freed by the first freeAll() once there has
// been no large allocation for kLargeHoldUs. A single large allocation is
// still freed by the next freeAll().
// ANDROID_EMU_BUMPPOOL_KEEP_LARGE=1 (or a threshold of 0) restores the old
// behaviour: every allocation counts, the storage grows to twice the total.
class BumpPool : public Allocator {
public:
    static constexpr size_t kDefaultLargeAllocThreshold = 8 * 1024 * 1024;
    // A generation with a large allocation within this time of the previous
    // one keeps a block for this time after it.
    static constexpr uint64_t kLargeHoldUs = 2 * 1000 * 1000;

    // Monotonic clock in microseconds; getHighResTimeUs if null (tests pass a
    // fake one).
    using NowUs = uint64_t (*)();

    // kDefaultLargeAllocThreshold, or 0 with ANDROID_EMU_BUMPPOOL_KEEP_LARGE=1.
    static size_t defaultLargeAllocThreshold() {
        static const size_t threshold = [] {
            const char* keep = getenv("ANDROID_EMU_BUMPPOOL_KEEP_LARGE");
            return (keep && strcmp(keep, "1") == 0) ? size_t(0) : kDefaultLargeAllocThreshold;
        }();
        return threshold;
    }

    BumpPool(size_t startingBytes = 4096,
             size_t largeAllocThreshold = defaultLargeAllocThreshold(),
             NowUs nowUs = nullptr)
        : mStorage(startingBytes / sizeof(uint64_t)),
          mLargeAllocThreshold(largeAllocThreshold),
          mNowUs(nowUs ? nowUs : &getHighResTimeUs) { }
    // All memory allocated by this pool
    // is automatically deleted when the pool
    // is deconstructed.
    ~BumpPool() {
        freeAll();
        free(mSpare);
    }

    void* alloc(size_t wantedSize) override {
        size_t padding = sizeof(uint64_t) - 1;
        if (wantedSize > SIZE_MAX - padding) {
            return nullptr;
        }
        size_t wantedSizeRoundedUp =
            sizeof(uint64_t) * ((wantedSize + padding) / (sizeof(uint64_t)));

        if (mLargeAllocThreshold && wantedSizeRoundedUp > mLargeAllocThreshold) {
            // Room for the entry first, so a bad_alloc cannot leak the block.
            mLargePtrs.reserve(mLargePtrs.size() + 1);
            if (mLargePtrs.empty()) {
                noteLargeGeneration();
            }
            LargeBlock block{nullptr, wantedSizeRoundedUp};
            if (mSpare && mSpareBytes >= wantedSizeRoundedUp &&
                mSpareBytes / 2 <= wantedSizeRoundedUp) {
                block = {mSpare, mSpareBytes};
                mSpare = nullptr;
                mSpareBytes = 0;
            } else {
                block.ptr = malloc(wantedSizeRoundedUp);
                if (!block.ptr) {
                    return nullptr;
                }
            }
            mLargePtrs.push_back(block);
            mLargeBytesThisGeneration += wantedSizeRoundedUp;
            return block.ptr;
        }

        if (wantedSizeRoundedUp > mStorage.size() * sizeof(uint64_t) - mAllocPos) {
            void* fallbackPtr = malloc(wantedSizeRoundedUp);
            if (!fallbackPtr) {
                return nullptr;
            }
            mTotalWantedThisGeneration += wantedSizeRoundedUp;
            mNeedRealloc = true;
            mFallbackPtrs.insert(fallbackPtr);
            return fallbackPtr;
        }
        mTotalWantedThisGeneration += wantedSizeRoundedUp;
        void* allocPtr = (void*)(((unsigned char*)mStorage.data()) + mAllocPos);
        mAllocPos += wantedSizeRoundedUp;
        return allocPtr;
    }

    void freeAll() {
        mAllocPos = 0;
        if (!mLargePtrs.empty() || mSpare) {
            releaseLarge();
        }
        if (mNeedRealloc) {
            mStorage.resize((mTotalWantedThisGeneration * 2) / sizeof(uint64_t));
            mNeedRealloc = false;
            for (auto ptr : mFallbackPtrs) {
                free(ptr);
            }
            mFallbackPtrs.clear();
        }
        mTotalWantedThisGeneration = 0;
    }

    // Bytes of the storage the next generation bumps from.
    size_t storageBytes() const { return mStorage.size() * sizeof(uint64_t); }
    // Bytes of the large block kept for reuse (0 if none).
    size_t spareBytes() const { return mSpareBytes; }
    // What the pool holds between generations: storage and kept block.
    size_t heldBytes() const { return storageBytes() + mSpareBytes; }
    size_t largeAllocThreshold() const { return mLargeAllocThreshold; }
    // Allocations over the threshold since the last freeAll() (statistics).
    size_t largeAllocsThisGeneration() const { return mLargePtrs.size(); }
    size_t largeBytesThisGeneration() const { return mLargeBytesThisGeneration; }

private:
    struct LargeBlock {
        void* ptr;
        size_t bytes;
    };

    // The first large allocation of a generation.
    void noteLargeGeneration() {
        const uint64_t now = mNowUs();
        if (mHaveLastLarge && now - mLastLargeUs < kLargeHoldUs) {
            mHoldUntilUs = now + kLargeHoldUs;
        }
        mHaveLastLarge = true;
        mLastLargeUs = now;
    }

    bool holdingLarge() {
        if (!mHoldUntilUs) return false;
        if (mNowUs() < mHoldUntilUs) return true;
        mHoldUntilUs = 0;
        return false;
    }

    // freeAll() for the large blocks: frees them, except that while holding
    // the last one is kept as the spare (replacing the old spare).
    void releaseLarge() {
        if (holdingLarge()) {
            if (!mLargePtrs.empty()) {
                free(mSpare);
                mSpare = mLargePtrs.back().ptr;
                mSpareBytes = mLargePtrs.back().bytes;
                mLargePtrs.pop_back();
            }
        } else if (mSpare) {
            free(mSpare);
            mSpare = nullptr;
            mSpareBytes = 0;
        }
        for (const auto& block : mLargePtrs) {
            free(block.ptr);
        }
        mLargePtrs.clear();
        mLargeBytesThisGeneration = 0;
    }

    AlignedBuf<uint64_t, 8> mStorage;
    const size_t mLargeAllocThreshold;
    NowUs mNowUs;
    std::vector<LargeBlock> mLargePtrs;
    size_t mLargeBytesThisGeneration = 0;
    void* mSpare = nullptr;
    size_t mSpareBytes = 0;
    bool mHaveLastLarge = false;
    uint64_t mLastLargeUs = 0;
    uint64_t mHoldUntilUs = 0;  // 0: not holding
    std::unordered_set<void*> mFallbackPtrs;
    size_t mAllocPos = 0;
    size_t mTotalWantedThisGeneration = 0;
    bool mNeedRealloc = false;
};

} // namespace base
} // namespace gfxstream
