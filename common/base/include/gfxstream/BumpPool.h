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

#include <algorithm>
#include <cstdint>
#include <new>

#include "gfxstream/Allocator.h"
#include "gfxstream/StreamMemoryStats.h"

namespace gfxstream::base {

// One arena per consumer (the decoder or the Vulkan stream). Returned pointers are valid
// until freeAll(). Neither that boundary nor destruction may race that consumer's alloc().
class BumpPool : public Allocator {
public:
    using Allocate = void* (*)(size_t);  // malloc-compatible; injectable for OOM tests.
    using Burst = LargeStreamBurst;

    explicit BumpPool(size_t startingBytes = 4096,
                      bool keepLarge = streamMemoryOption("ANDROID_EMU_BUMPPOOL_KEEP_LARGE"),
                      Burst::Now now = Burst::Clock::now, Allocate allocate = std::malloc,
                      StreamMemoryCounter* stats = streamMemoryCounter(StreamMemoryClass::OtherPool))
        : mCap(keepLarge ? kMaxAligned : std::max(startingBytes & ~kMask, Burst::kLarge)),
          mKeepLarge(keepLarge),
          mNow(now),
          mAllocate(allocate),
          mStats(stats) {
        resizeArena(startingBytes & ~kMask);
    }

    BumpPool(const BumpPool&) = delete;
    BumpPool& operator=(const BumpPool&) = delete;

    ~BumpPool() override {
        // Destruction must never allocate or promote scratch storage.
        releaseBlocks(nullptr);
        freeBlock(mSpare);
        if (mStats && mCapacity) mStats->remove(mCapacity);
        std::free(mStorage);
    }

    void* alloc(size_t wantedSize) override {
        if (wantedSize > kMaxAligned) return nullptr;
        const size_t size = (std::max(wantedSize, size_t{1}) + kMask) & ~kMask;
        if (!mKeepLarge && size > Burst::kLarge) return allocBlock(size, true);

        void* result;
        if (size <= mCapacity - mPos) {
            result = mStorage + mPos;
            mPos += size;
        } else {
            result = allocBlock(size, false);
            if (!result) return nullptr;
        }
        mWanted += std::min(size, mCap - mWanted);
        return result;
    }

    void freeAll() {
        // Only this generation's first dedicated block notes the burst. Several allocations
        // in one command are not several commands. Hold one compatible block at most.
        if (mLarge) {
            const auto now = mNow();
            mBurst.note(now);
            if (mBurst.holding(now)) {
                freeBlock(mSpare);
                mSpare = mLarge;
            } else {
                freeBlock(mSpare);
                mSpare = nullptr;
            }
        } else if (mSpare && !mBurst.holding(mNow())) {
            freeBlock(mSpare);
            mSpare = nullptr;
        }
        releaseBlocks(mSpare);
        mLarge = nullptr;
        mPos = 0;
        if (mWanted > mCapacity) {
            // At this point no old pointers are live. On failure keep the old arena;
            // subsequent generations can keep using malloc blocks and retry promotion.
            resizeArena(mWanted <= mCap / 2 ? mWanted * 2 : mCap);
        }
        mWanted = 0;
    }

    size_t storageBytes() const { return mCapacity; }
    size_t spareBytes() const { return mSpare ? mSpare->size : 0; }

private:
    static constexpr size_t kMask = alignof(uint64_t) - 1;
    static constexpr size_t kMaxAligned = SIZE_MAX & ~kMask;

    struct alignas(uint64_t) Block {
        Block* next;
        size_t size;
    };

    void* allocBlock(size_t size, bool dedicated) {
        Block* block = nullptr;
        if (dedicated && mSpare) {
            if (!mBurst.holding(mNow())) {
                freeBlock(mSpare);
                mSpare = nullptr;
            } else if (mSpare->size >= size && mSpare->size / 2 <= size) {
                block = mSpare;
                mSpare = nullptr;
                block->next = mBlocks;
            }
        }
        if (!block) {
            if (size > SIZE_MAX - sizeof(Block)) return nullptr;
            void* raw = mAllocate(size + sizeof(Block));
            if (!raw) return nullptr;
            block = new (raw) Block{mBlocks, size};
            if (mStats) mStats->add(size + sizeof(Block), dedicated);
        }
        mBlocks = block;
        if (dedicated) mLarge = block;
        return block + 1;
    }

    void freeBlock(Block* block) {
        if (!block) return;
        if (mStats) mStats->remove(block->size + sizeof(Block));
        std::free(block);
    }

    void releaseBlocks(Block* spare) {
        while (mBlocks) {
            Block* block = mBlocks;
            mBlocks = block->next;
            if (block != spare) freeBlock(block);
        }
    }

    void resizeArena(size_t size) {
        if (!size) return;
        auto* next = static_cast<unsigned char*>(mAllocate(size));
        if (!next) return;
        if (mStats) {
            if (mCapacity) mStats->remove(mCapacity);
            mStats->add(size, size > Burst::kLarge);
        }
        std::free(mStorage);
        mStorage = next;
        mCapacity = size;
    }

    const size_t mCap;
    const bool mKeepLarge;
    const Burst::Now mNow;
    const Allocate mAllocate;
    StreamMemoryCounter* const mStats;
    Burst mBurst;
    unsigned char* mStorage = nullptr;
    Block* mBlocks = nullptr;
    Block* mLarge = nullptr;
    Block* mSpare = nullptr;
    size_t mCapacity = 0;
    size_t mPos = 0;
    size_t mWanted = 0;
};

}  // namespace gfxstream::base
