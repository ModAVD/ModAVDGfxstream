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

// Tests for the per-minute memory line and the large-buffer line budget
// (ModAVD/ModAVD#254), and for ReadBuffer's part of the counters.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include "read_buffer.h"
#include "render-utils/memory_diagnostics.h"

namespace gfxstream {
namespace host {
namespace {

using Clock = MemoryDiagnostics::Clock;

Clock::time_point gNow;
Clock::time_point FakeNow() { return gNow; }

size_t FourContexts() { return 4; }

TEST(MemoryDiagnostics, EmptyWhenNothingCounted) {
    MemoryDiagnostics d(&FakeNow);
    EXPECT_EQ(d.summaryLine("W"), "");
}

TEST(MemoryDiagnostics, SummaryLine) {
    MemoryDiagnostics d(&FakeNow);
    d.vkMemoryAllocated(1, 0x1, 1000);
    d.vkMemoryAllocated(1, 0x1, 500);
    d.vkMemoryAllocated(3, 0xe, 64);
    d.vkMemoryAllocated(4, 0x7, 10);
    d.vkMemoryFreed(4, 10);  // type 4 has nothing live: not listed
    d.emulatedImageCreated(2000, 300);
    d.emulatedImageCreated(100, 20);
    d.emulatedImageDestroyed(100, 20);
    d.readBufferResized(131072);
    d.readBufferLargeGrow();
    d.vkPoolResized(4096);
    d.vkPoolLargeAlloc();
    d.setAstcContextCounter(&FourContexts);
    EXPECT_EQ(d.summaryLine("2026-11-29T00:00:00.000"),
              "MAS: memory vkAllocBytes=1564 vkAllocBlocks=3 vkTypes=1:0x1:1500/2,3:0xe:64/1 "
              "emulatedImages=1 emulatedDecodedBytes=2000 emulatedCompressedBytes=300 "
              "astcCpuContexts=4 readBufBytes=131072 readBufLargeGrows=1 vkPoolBytes=4096 "
              "vkPoolLargeAllocs=1 wall=2026-11-29T00:00:00.000");
}

TEST(MemoryDiagnostics, LargeBufferLineBudget) {
    gNow = Clock::time_point{} + std::chrono::hours(1);
    MemoryDiagnostics d(&FakeNow);
    uint64_t suppressed = 99;
    for (unsigned i = 0; i < MemoryDiagnostics::kLargeLinesAtFirst; ++i) {
        ASSERT_TRUE(d.takeLargeBufferLine(&suppressed));
        EXPECT_EQ(suppressed, 0u);
    }
    EXPECT_FALSE(d.takeLargeBufferLine(&suppressed));
    gNow += std::chrono::seconds(59);
    EXPECT_FALSE(d.takeLargeBufferLine(&suppressed));
    gNow += std::chrono::seconds(1);
    EXPECT_TRUE(d.takeLargeBufferLine(&suppressed));
    EXPECT_EQ(suppressed, 2u);
    EXPECT_FALSE(d.takeLargeBufferLine(&suppressed));
    gNow += std::chrono::minutes(1);
    EXPECT_TRUE(d.takeLargeBufferLine(&suppressed));
    EXPECT_EQ(suppressed, 1u);
}

// A fake stream with one packet of |size| bytes.
class OnePacketStream : public IOStream {
   public:
    explicit OnePacketStream(uint32_t size) : IOStream(0), mData(size, 0) {
        const uint32_t opcode = 20061;  // OP_vkCreatePipelineCache
        std::memcpy(mData.data(), &opcode, 4);
        std::memcpy(mData.data() + 4, &size, 4);
    }
    void* allocBuffer(size_t) override { return nullptr; }
    int commitBuffer(size_t) override { return -1; }
    int writeFully(const void*, size_t) override { return -1; }
    const unsigned char* readFully(void*, size_t) override { return nullptr; }
    void* getDmaForReading(uint64_t) override { return nullptr; }
    void unlockDma(uint64_t) override {}

   protected:
    const unsigned char* readRaw(void* buf, size_t* inout_len) override {
        const size_t n = std::min(*inout_len, mData.size() - mPos);
        if (!n) return nullptr;
        std::memcpy(buf, mData.data() + mPos, n);
        mPos += n;
        *inout_len = n;
        return static_cast<const unsigned char*>(buf);
    }
    void onSave(gfxstream::Stream*) override {}
    unsigned char* onLoad(gfxstream::Stream*) override { return nullptr; }

   private:
    std::vector<uint8_t> mData;
    size_t mPos = 0;
};

// ReadBuffer keeps the global counters in step with its size.
TEST(MemoryDiagnostics, ReadBufferCounters) {
    auto& d = MemoryDiagnostics::get();
    const int64_t bytesBefore = d.readBufBytes();
    const uint64_t growsBefore = d.readBufLargeGrows();
    {
        ReadBuffer readBuf(128 * 1024, ReadBuffer::LargePackets::kShrink);
        EXPECT_EQ(d.readBufBytes(), bytesBefore + 128 * 1024);
        const uint32_t size = 12 * 1024 * 1024;
        OnePacketStream stream(size);
        ASSERT_GT(readBuf.getData(&stream, 8), 0);
        ASSERT_GT(readBuf.getData(&stream, size), 0);
        EXPECT_EQ(d.readBufBytes(), bytesBefore + static_cast<int64_t>(readBuf.size()));
        EXPECT_EQ(d.readBufLargeGrows(), growsBefore + 1);
        readBuf.consume(size);
        readBuf.getData(&stream, 1);  // shrinks, then finds the stream empty
        EXPECT_EQ(readBuf.size(), 128u * 1024);
        EXPECT_EQ(d.readBufBytes(), bytesBefore + 128 * 1024);
    }
    EXPECT_EQ(d.readBufBytes(), bytesBefore);
}

}  // namespace
}  // namespace host
}  // namespace gfxstream
