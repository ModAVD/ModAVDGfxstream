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
// ANDROID_EMU_BUMPPOOL_KEEP_LARGE=1 (or a threshold of 0) restores the old
// behaviour: every allocation counts, the storage grows to twice the total.
class BumpPool : public Allocator {
public:
    static constexpr size_t kDefaultLargeAllocThreshold = 8 * 1024 * 1024;

    // kDefaultLargeAllocThreshold, or 0 with ANDROID_EMU_BUMPPOOL_KEEP_LARGE=1.
    static size_t defaultLargeAllocThreshold() {
        static const size_t threshold = [] {
            const char* keep = getenv("ANDROID_EMU_BUMPPOOL_KEEP_LARGE");
            return (keep && strcmp(keep, "1") == 0) ? size_t(0) : kDefaultLargeAllocThreshold;
        }();
        return threshold;
    }

    BumpPool(size_t startingBytes = 4096,
             size_t largeAllocThreshold = defaultLargeAllocThreshold())
        : mStorage(startingBytes / sizeof(uint64_t)),
          mLargeAllocThreshold(largeAllocThreshold) { }
    // All memory allocated by this pool
    // is automatically deleted when the pool
    // is deconstructed.
    ~BumpPool() {
        freeAll();
    }

    void* alloc(size_t wantedSize) override {
        size_t padding = sizeof(uint64_t) - 1;
        if (wantedSize > SIZE_MAX - padding) {
            return nullptr;
        }
        size_t wantedSizeRoundedUp =
            sizeof(uint64_t) * ((wantedSize + padding) / (sizeof(uint64_t)));

        if (mLargeAllocThreshold && wantedSizeRoundedUp > mLargeAllocThreshold) {
            void* largePtr = malloc(wantedSizeRoundedUp);
            if (!largePtr) {
                return nullptr;
            }
            mLargePtrs.push_back(largePtr);
            mLargeBytesThisGeneration += wantedSizeRoundedUp;
            return largePtr;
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
        for (auto ptr : mLargePtrs) {
            free(ptr);
        }
        mLargePtrs.clear();
        mLargeBytesThisGeneration = 0;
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
    size_t largeAllocThreshold() const { return mLargeAllocThreshold; }
    // Allocations over the threshold since the last freeAll() (statistics).
    size_t largeAllocsThisGeneration() const { return mLargePtrs.size(); }
    size_t largeBytesThisGeneration() const { return mLargeBytesThisGeneration; }

private:
    AlignedBuf<uint64_t, 8> mStorage;
    const size_t mLargeAllocThreshold;
    std::vector<void*> mLargePtrs;
    size_t mLargeBytesThisGeneration = 0;
    std::unordered_set<void*> mFallbackPtrs;
    size_t mAllocPos = 0;
    size_t mTotalWantedThisGeneration = 0;
    bool mNeedRealloc = false;
};

} // namespace base
} // namespace gfxstream
