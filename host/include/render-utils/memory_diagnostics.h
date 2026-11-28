// Copyright (C) 2026 The Android Open Source Project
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

// MAS local (ModAVD/ModAVD#254): counters for where the emulator's commit goes
// outside the guest RAM, logged once a minute with the readback statistics
// (ReadbackDiagnostics), and a rate limit for the lines about large stream
// buffers. Header only; one instance per process (the libraries are all
// linked into the one backend DLL).
//
// One line per minute, only when something is counted:
//   MAS: memory vkAllocBytes=... vkAllocBlocks=... vkTypes=1:0x1:754800000/48,3:0xe:...
//       emulatedImages=31 emulatedDecodedBytes=... emulatedCompressedBytes=...
//       astcCpuContexts=4 readBufBytes=... readBufLargeGrows=1 vkPoolBytes=...
//       vkPoolLargeAllocs=1 wall=...
// vkTypes: host memory type index : property flags : live bytes / live blocks,
// for every type with a live block.

#include <stdint.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <mutex>
#include <string>

#include "gfxstream/common/logging.h"

namespace gfxstream {
namespace host {

class MemoryDiagnostics {
   public:
    static constexpr size_t kMaxMemoryTypes = 32;  // VK_MAX_MEMORY_TYPES
    // Stream buffers / pool storage over this get a line of their own.
    static constexpr size_t kLargeBufferBytes = 8 * 1024 * 1024;
    // At most this many such lines, then one a minute.
    static constexpr unsigned kLargeLinesAtFirst = 20;

    using Clock = std::chrono::steady_clock;
    using Now = Clock::time_point (*)();

    explicit MemoryDiagnostics(Now now = Clock::now) : mNow(now) {}

    static MemoryDiagnostics& get() {
        static MemoryDiagnostics diagnostics;
        return diagnostics;
    }

    // Guest vkAllocateMemory / vkFreeMemory, by host memory type.
    void vkMemoryAllocated(uint32_t typeIndex, uint32_t propertyFlags, uint64_t bytes) {
        if (typeIndex >= kMaxMemoryTypes) typeIndex = kMaxMemoryTypes - 1;
        auto& type = mVkTypes[typeIndex];
        type.bytes += static_cast<int64_t>(bytes);
        ++type.blocks;
        type.flags = propertyFlags;
    }
    void vkMemoryFreed(uint32_t typeIndex, uint64_t bytes) {
        if (typeIndex >= kMaxMemoryTypes) typeIndex = kMaxMemoryTypes - 1;
        auto& type = mVkTypes[typeIndex];
        type.bytes -= static_cast<int64_t>(bytes);
        --type.blocks;
    }

    // Images whose compressed format the host does not support: the decoded
    // image and the images holding the original compressed blocks.
    void emulatedImageCreated(uint64_t decodedBytes, uint64_t compressedBytes) {
        ++mEmulatedImages;
        mEmulatedDecodedBytes += static_cast<int64_t>(decodedBytes);
        mEmulatedCompressedBytes += static_cast<int64_t>(compressedBytes);
    }
    void emulatedImageDestroyed(uint64_t decodedBytes, uint64_t compressedBytes) {
        --mEmulatedImages;
        mEmulatedDecodedBytes -= static_cast<int64_t>(decodedBytes);
        mEmulatedCompressedBytes -= static_cast<int64_t>(compressedBytes);
    }

    // Bytes held by all render threads' ReadBuffers (signed deltas).
    void readBufferResized(int64_t deltaBytes) { mReadBufBytes += deltaBytes; }
    void readBufferLargeGrow() { ++mReadBufLargeGrows; }
    // Bytes of storage of the Vulkan decoders' stream pools (signed deltas),
    // and allocations that went past the pool (over its large threshold).
    void vkPoolResized(int64_t deltaBytes) { mVkPoolBytes += deltaBytes; }
    void vkPoolLargeAlloc() { ++mVkPoolLargeAllocs; }

    // Live AstcCpuDecompressor contexts. Set by the FrameBuffer (the
    // decompressor lives in a library this header cannot depend on).
    void setAstcContextCounter(size_t (*counter)()) { mAstcContexts = counter; }

    // Whether a line about a large buffer may be logged now: the first
    // kLargeLinesAtFirst, then one a minute. |suppressed| gets how many were
    // not logged since the last one that was.
    bool takeLargeBufferLine(uint64_t* suppressed) {
        std::lock_guard<std::mutex> lock(mLineMutex);
        const auto now = mNow();
        if (mLinesLogged < kLargeLinesAtFirst || now - mLastLine >= std::chrono::minutes(1)) {
            ++mLinesLogged;
            mLastLine = now;
            *suppressed = mLinesSuppressed;
            mLinesSuppressed = 0;
            return true;
        }
        ++mLinesSuppressed;
        return false;
    }

    // The per-minute line, or an empty string when nothing is counted.
    std::string summaryLine(const char* wall) const {
        std::string types;
        int64_t totalBytes = 0, totalBlocks = 0;
        for (size_t i = 0; i < kMaxMemoryTypes; ++i) {
            const int64_t bytes = mVkTypes[i].bytes.load();
            const int64_t blocks = mVkTypes[i].blocks.load();
            if (!blocks && !bytes) continue;
            totalBytes += bytes;
            totalBlocks += blocks;
            char item[96];
            snprintf(item, sizeof(item), "%s%zu:0x%x:%lld/%lld", types.empty() ? "" : ",", i,
                     mVkTypes[i].flags.load(), static_cast<long long>(bytes),
                     static_cast<long long>(blocks));
            types += item;
        }
        const auto counter = mAstcContexts.load();
        const size_t astc = counter ? counter() : 0;
        const int64_t images = mEmulatedImages.load();
        const int64_t readBuf = mReadBufBytes.load();
        const int64_t pool = mVkPoolBytes.load();
        if (!totalBlocks && !totalBytes && !images && !astc && !readBuf && !pool) return {};
        char line[512];
        snprintf(line, sizeof(line),
                 "MAS: memory vkAllocBytes=%lld vkAllocBlocks=%lld vkTypes=%s "
                 "emulatedImages=%lld emulatedDecodedBytes=%lld emulatedCompressedBytes=%lld "
                 "astcCpuContexts=%zu readBufBytes=%lld readBufLargeGrows=%llu vkPoolBytes=%lld "
                 "vkPoolLargeAllocs=%llu wall=%s",
                 static_cast<long long>(totalBytes), static_cast<long long>(totalBlocks),
                 types.empty() ? "-" : types.c_str(), static_cast<long long>(images),
                 static_cast<long long>(mEmulatedDecodedBytes.load()),
                 static_cast<long long>(mEmulatedCompressedBytes.load()), astc,
                 static_cast<long long>(readBuf),
                 static_cast<unsigned long long>(mReadBufLargeGrows.load()),
                 static_cast<long long>(pool),
                 static_cast<unsigned long long>(mVkPoolLargeAllocs.load()), wall);
        return line;
    }

    int64_t readBufBytes() const { return mReadBufBytes.load(); }
    uint64_t readBufLargeGrows() const { return mReadBufLargeGrows.load(); }
    int64_t vkPoolBytes() const { return mVkPoolBytes.load(); }
    uint64_t vkPoolLargeAllocs() const { return mVkPoolLargeAllocs.load(); }

    void logSummary(const char* wall) const {
        const std::string line = summaryLine(wall);
        if (!line.empty()) GFXSTREAM_INFO("%s", line.c_str());
    }

   private:
    struct VkType {
        std::atomic<int64_t> bytes{0};
        std::atomic<int64_t> blocks{0};
        std::atomic<uint32_t> flags{0};
    };
    std::array<VkType, kMaxMemoryTypes> mVkTypes{};
    std::atomic<int64_t> mEmulatedImages{0};
    std::atomic<int64_t> mEmulatedDecodedBytes{0};
    std::atomic<int64_t> mEmulatedCompressedBytes{0};
    std::atomic<int64_t> mReadBufBytes{0};
    std::atomic<uint64_t> mReadBufLargeGrows{0};
    std::atomic<int64_t> mVkPoolBytes{0};
    std::atomic<uint64_t> mVkPoolLargeAllocs{0};
    std::atomic<size_t (*)()> mAstcContexts{nullptr};

    Now mNow;
    std::mutex mLineMutex;
    unsigned mLinesLogged = 0;
    uint64_t mLinesSuppressed = 0;
    Clock::time_point mLastLine{};
};

}  // namespace host
}  // namespace gfxstream
