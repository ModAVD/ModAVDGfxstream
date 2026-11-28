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

// Tests for ReadBuffer's growth and shrinking around large packets
// (ModAVD/ModAVD#254), driven by a copy of RenderThread::main()'s read loop
// against a fake stream. Every packet is checked byte for byte when it is
// "decoded", so data lost or moved wrongly by a shrink shows up as a mismatch.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "read_buffer.h"
#include "render-utils/memory_diagnostics.h"

namespace gfxstream {
namespace host {
namespace {

constexpr size_t kDefaultSize = 128 * 1024;  // RenderThread's kStreamBufferSize
constexpr size_t kMiB = 1024 * 1024;

// Fake clock for the large-packet hold; RunLoop() advances it per packet.
uint64_t gFakeNowUs = 0;
uint64_t FakeNowUs() { return gFakeNowUs; }

uint8_t PatternByte(uint32_t packet, size_t i) {
    return static_cast<uint8_t>((i * 31 + packet * 7) % 251);
}

// Packets as the guest encoder writes them: opcode, total size, payload.
std::vector<uint8_t> MakeStream(const std::vector<uint32_t>& sizes) {
    std::vector<uint8_t> out;
    for (uint32_t p = 0; p < sizes.size(); ++p) {
        const uint32_t size = sizes[p];
        const uint32_t opcode = 20000 + p;
        const size_t base = out.size();
        out.resize(base + size);
        std::memcpy(&out[base], &opcode, 4);
        std::memcpy(&out[base + 4], &size, 4);
        for (size_t i = 8; i < size; ++i) out[base + i] = PatternByte(p, i);
    }
    return out;
}

// Hands out the data in chunks of at most |chunk| bytes. read() returns 0 once
// at each offset in |stalls| (as a ring stream with no data yet would), and at
// the end.
class FakeStream : public IOStream {
   public:
    FakeStream(std::vector<uint8_t> data, size_t chunk, std::vector<size_t> stalls = {})
        : IOStream(0), mData(std::move(data)), mChunk(chunk), mStalls(std::move(stalls)) {}

    void* allocBuffer(size_t) override { return nullptr; }
    int commitBuffer(size_t) override { return -1; }
    int writeFully(const void*, size_t) override { return -1; }
    const unsigned char* readFully(void*, size_t) override { return nullptr; }
    void* getDmaForReading(uint64_t) override { return nullptr; }
    void unlockDma(uint64_t) override {}
    bool drained() const { return mPos == mData.size(); }

   protected:
    const unsigned char* readRaw(void* buf, size_t* inout_len) override {
        if (!mStalls.empty() && mStalls.front() == mPos) {
            mStalls.erase(mStalls.begin());
            return nullptr;
        }
        size_t n = std::min({*inout_len, mChunk, mData.size() - mPos});
        if (!mStalls.empty()) n = std::min(n, mStalls.front() - mPos);
        if (n == 0) return nullptr;
        std::memcpy(buf, &mData[mPos], n);
        mPos += n;
        *inout_len = n;
        return static_cast<const unsigned char*>(buf);
    }
    void onSave(gfxstream::Stream*) override {}
    unsigned char* onLoad(gfxstream::Stream*) override { return nullptr; }

   private:
    std::vector<uint8_t> mData;
    size_t mChunk;
    std::vector<size_t> mStalls;
    size_t mPos = 0;
};

struct Decoded {
    uint32_t size;
    size_t bufferSizeAtDecode;
};

struct LoopResult {
    std::vector<Decoded> packets;
    size_t maxBufferSize = 0;
    size_t finalBufferSize = 0;
    bool contentsOk = true;
};

// RenderThread::main()'s loop: read until a whole packet is there, decode
// (check and consume) every complete packet, repeat until the stream is dry.
// The fake clock advances |usPerPacket| after each packet.
LoopResult RunLoop(ReadBuffer& readBuf, FakeStream& stream, size_t expectedPackets,
                   uint64_t usPerPacket = 0) {
    LoopResult r;
    bool anyProgress = false;
    while (r.packets.size() < expectedPackets) {
        uint32_t packetSize;
        if (readBuf.validData() >= 8) {
            std::memcpy(&packetSize, readBuf.buf() + 4, sizeof(uint32_t));
        } else {
            packetSize = 8;
        }
        if (!anyProgress) {
            packetSize = std::max(packetSize, static_cast<uint32_t>(readBuf.validData() + 1));
        }
        if (packetSize > readBuf.validData()) {
            const int stat = readBuf.getData(&stream, packetSize);
            r.maxBufferSize = std::max(r.maxBufferSize, readBuf.size());
            if (stat <= 0) {
                if (stream.drained()) break;
                continue;  // a stall: try again, as the render thread would
            }
        }
        anyProgress = false;
        while (readBuf.validData() >= 8) {
            uint32_t opcode, size;
            std::memcpy(&opcode, readBuf.buf(), 4);
            std::memcpy(&size, readBuf.buf() + 4, 4);
            if (size > readBuf.validData()) break;
            const uint32_t p = opcode - 20000;
            if (p != r.packets.size()) r.contentsOk = false;
            for (size_t i = 8; i < size && r.contentsOk; ++i) {
                if (readBuf.buf()[i] != PatternByte(p, i)) r.contentsOk = false;
            }
            r.packets.push_back({size, readBuf.size()});
            readBuf.consume(size);
            gFakeNowUs += usPerPacket;
            anyProgress = true;
        }
    }
    // The render thread then goes back to getData() and waits for more; a
    // shrink happens before that wait.
    if (r.packets.size() == expectedPackets) {
        readBuf.getData(&stream, readBuf.validData() + 1);
    }
    r.finalBufferSize = readBuf.size();
    return r;
}

size_t RoundUp64K(size_t size) { return (size + 65535) / 65536 * 65536; }

TEST(ReadBuffer, SmallPacketsKeepDefaultSize) {
    std::vector<uint32_t> sizes;
    for (int i = 0; i < 2000; ++i) sizes.push_back(16 + (i * 37) % 4000);
    FakeStream stream(MakeStream(sizes), 4096);
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    EXPECT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.maxBufferSize, kDefaultSize);
    EXPECT_EQ(r.finalBufferSize, kDefaultSize);
}

// The vkCreatePipelineCache case: one huge packet among small ones.
TEST(ReadBuffer, LargePacketGetsJustEnoughAndShrinksAfterwards) {
    const uint32_t large = 20 * kMiB + 12345;
    for (size_t chunk : {size_t(4096), size_t(256 * 1024), SIZE_MAX}) {
        SCOPED_TRACE(chunk);
        const std::vector<uint32_t> sizes = {64, 200, large, 64, 300, 5000, 64};
        FakeStream stream(MakeStream(sizes), chunk);
        ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
        const auto r = RunLoop(readBuf, stream, sizes.size());
        EXPECT_TRUE(r.contentsOk);
        ASSERT_EQ(r.packets.size(), sizes.size());
        EXPECT_EQ(r.packets[2].bufferSizeAtDecode, RoundUp64K(large));
        EXPECT_EQ(r.maxBufferSize, RoundUp64K(large));
        // Small packets that came in with the tail of the large one are
        // decoded from the large buffer; after that it is back to the default.
        EXPECT_EQ(r.finalBufferSize, kDefaultSize);
    }
}

// Data that came in with the large packet but is not consumed yet survives
// the shrink (the whole stream arrives in one read).
TEST(ReadBuffer, UnconsumedDataSurvivesShrink) {
    const uint32_t large = 9 * kMiB + 1000;  // 64 KiB - 1000 of slack
    std::vector<uint32_t> sizes = {large};
    for (int i = 0; i < 200; ++i) sizes.push_back(8 + i * 3);
    FakeStream stream(MakeStream(sizes), SIZE_MAX);
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.finalBufferSize, kDefaultSize);
}

// Up to the threshold the growth is the old one (at least twice the packet)
// and the buffer keeps that size.
TEST(ReadBuffer, MediumPacketsKeepOldGrowth) {
    std::vector<uint32_t> sizes = {64, 1 * kMiB, 64, 64, 1 * kMiB, 64};
    FakeStream stream(MakeStream(sizes), 64 * 1024);
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_GE(r.packets[1].bufferSizeAtDecode, 2 * kMiB - kDefaultSize);
    EXPECT_LE(r.maxBufferSize, ReadBuffer::kLargePacketThreshold);
    EXPECT_EQ(r.finalBufferSize, r.packets[1].bufferSizeAtDecode);
    EXPECT_EQ(r.packets[4].bufferSizeAtDecode, r.packets[1].bufferSizeAtDecode);
}

// A packet over half the threshold (twice of it would be over) gets the
// threshold, which then is the normal size.
TEST(ReadBuffer, PacketNearThresholdGetsThreshold) {
    std::vector<uint32_t> sizes = {64, 6 * kMiB, 64};
    FakeStream stream(MakeStream(sizes), 64 * 1024);
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.packets[1].bufferSizeAtDecode, ReadBuffer::kLargePacketThreshold);
    EXPECT_EQ(r.finalBufferSize, ReadBuffer::kLargePacketThreshold);
}

// After a large packet, a medium one gets what the normal growth gives it,
// not the large buffer, and that is the normal size from then on. The slack
// after the large packet holds the medium packet's header, so the shrink
// already knows its size.
TEST(ReadBuffer, MediumPacketAfterLargeOne) {
    std::vector<uint32_t> sizes = {64, 30 * kMiB - 1000, 1 * kMiB, 64, 64};
    FakeStream stream(MakeStream(sizes), 64 * 1024);
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_GE(r.packets[2].bufferSizeAtDecode, 1 * kMiB);
    EXPECT_LE(r.packets[2].bufferSizeAtDecode, 2 * kMiB);
    EXPECT_EQ(r.finalBufferSize, r.packets[2].bufferSizeAtDecode);
}

// Large packets back to back (within the hold time) reuse the buffer when the
// next one fits, also a much smaller one; the buffer goes back to the default
// once no large packet has come for the hold time. The slack left by rounding
// up holds the next header, so getData() knows the next size.
TEST(ReadBuffer, LargePacketsBackToBack) {
    std::vector<uint32_t> sizes = {40 * kMiB - 1000, 40 * kMiB - 100, 10 * kMiB, 64};
    FakeStream stream(MakeStream(sizes), 1 * kMiB);
    gFakeNowUs = 1000;
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink, FakeNowUs);
    const auto r = RunLoop(readBuf, stream, sizes.size(), 1000);
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.packets[0].bufferSizeAtDecode, 40 * kMiB);
    EXPECT_EQ(r.packets[1].bufferSizeAtDecode, 40 * kMiB);
    EXPECT_EQ(r.packets[2].bufferSizeAtDecode, 40 * kMiB);
    EXPECT_EQ(r.finalBufferSize, 40 * kMiB);
    // Still held just before the hold time is over, given back after it.
    gFakeNowUs += ReadBuffer::kLargeHoldUs - 4000;
    readBuf.getData(&stream, readBuf.validData() + 1);
    EXPECT_EQ(readBuf.size(), 40 * kMiB);
    gFakeNowUs += 4000;
    readBuf.getData(&stream, readBuf.validData() + 1);
    EXPECT_EQ(readBuf.size(), kDefaultSize);
}

// Large packets further apart than the hold time are each given back at
// once, and a much smaller large packet gets a smaller buffer.
TEST(ReadBuffer, LargePacketsFarApart) {
    std::vector<uint32_t> sizes = {40 * kMiB - 1000, 40 * kMiB - 100, 10 * kMiB, 64};
    FakeStream stream(MakeStream(sizes), 1 * kMiB);
    gFakeNowUs = 1000;
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink, FakeNowUs);
    const auto r = RunLoop(readBuf, stream, sizes.size(), ReadBuffer::kLargeHoldUs + 1);
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.packets[0].bufferSizeAtDecode, 40 * kMiB);
    EXPECT_EQ(r.packets[1].bufferSizeAtDecode, 40 * kMiB);
    EXPECT_EQ(r.packets[2].bufferSizeAtDecode, 10 * kMiB);
    EXPECT_EQ(r.finalBufferSize, kDefaultSize);
}

// A large packet every "frame" among small ones (the per-frame command buffer
// case, ModAVD/ModAVD#254 review P2-1): from the second one on the large
// buffer is kept, so there are only two large allocations in all; it is given
// back once the large packets stop for the hold time.
std::vector<uint32_t> FrameSizes(int frames, uint32_t large) {
    std::vector<uint32_t> sizes;
    for (int f = 0; f < frames; ++f) {
        sizes.push_back(large);
        for (int i = 0; i < 20; ++i) sizes.push_back(64 + 16 * i);
    }
    sizes.push_back(64);
    return sizes;
}

TEST(ReadBuffer, RepeatedLargePacketsKeepTheBuffer) {
    // 21 packets a frame, 1 ms each: a large packet every 21 ms; 75 ms each:
    // every 1.575 s, so the hold has to be renewed by every large packet.
    for (uint64_t usPerPacket : {uint64_t(1000), uint64_t(75000)}) {
        SCOPED_TRACE(usPerPacket);
        const uint32_t large = 10 * kMiB + 4321;
        const auto sizes = FrameSizes(10, large);
        FakeStream stream(MakeStream(sizes), 4096);
        gFakeNowUs = 1000;
        ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink, FakeNowUs);
        const uint64_t growsBefore = MemoryDiagnostics::get().readBufLargeGrows();
        const auto r = RunLoop(readBuf, stream, sizes.size(), usPerPacket);
        EXPECT_TRUE(r.contentsOk);
        ASSERT_EQ(r.packets.size(), sizes.size());
        EXPECT_EQ(MemoryDiagnostics::get().readBufLargeGrows() - growsBefore, 2u);
        // The last small packet of the first frame is decoded from the default
        // buffer (the first large packet alone is given back), the last one of
        // every later frame from the kept large buffer.
        EXPECT_EQ(r.packets[20].bufferSizeAtDecode, kDefaultSize);
        for (size_t f = 1; f < 10; ++f) {
            SCOPED_TRACE(f);
            EXPECT_EQ(r.packets[f * 21].bufferSizeAtDecode, RoundUp64K(large));
            EXPECT_EQ(r.packets[f * 21 + 20].bufferSizeAtDecode, RoundUp64K(large));
        }
        EXPECT_EQ(r.finalBufferSize, RoundUp64K(large));
        gFakeNowUs += ReadBuffer::kLargeHoldUs;
        readBuf.getData(&stream, readBuf.validData() + 1);
        EXPECT_EQ(readBuf.size(), kDefaultSize);
    }
}

// The same with the large packets more than the hold time apart: every one is
// given back, as without the hold.
TEST(ReadBuffer, LargePacketsEveryFewSecondsAreGivenBack) {
    const uint32_t large = 10 * kMiB + 4321;
    const auto sizes = FrameSizes(5, large);
    FakeStream stream(MakeStream(sizes), 4096);
    gFakeNowUs = 1000;
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink, FakeNowUs);
    const uint64_t growsBefore = MemoryDiagnostics::get().readBufLargeGrows();
    // 21 packets a frame, 100 ms each: a large packet every 2.1 s.
    const auto r = RunLoop(readBuf, stream, sizes.size(), 100 * 1000);
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(MemoryDiagnostics::get().readBufLargeGrows() - growsBefore, 5u);
    for (size_t f = 0; f < 5; ++f) {
        EXPECT_EQ(r.packets[f * 21 + 20].bufferSizeAtDecode, kDefaultSize);
    }
    EXPECT_EQ(r.finalBufferSize, kDefaultSize);
}

// A large packet that arrives in many pieces counts once: it does not start
// the hold by itself.
TEST(ReadBuffer, PiecesOfOneLargePacketCountOnce) {
    const uint32_t large = 16 * kMiB;
    std::vector<uint32_t> sizes = {64, large, 64};
    const size_t start = 64;
    std::vector<size_t> stalls;
    for (size_t at = start + 100; at < start + large; at += 1 * kMiB) stalls.push_back(at);
    FakeStream stream(MakeStream(sizes), 512 * 1024, stalls);
    gFakeNowUs = 1000;
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink, FakeNowUs);
    const auto r = RunLoop(readBuf, stream, sizes.size(), 10);
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.packets[1].bufferSizeAtDecode, RoundUp64K(large));
    EXPECT_EQ(r.finalBufferSize, kDefaultSize);
}

// A large packet that arrives in pieces (the stream runs dry in between, so
// getData() returns early) is not shrunk away before it is complete.
TEST(ReadBuffer, NoShrinkWhileLargePacketIsIncomplete) {
    const uint32_t large = 16 * kMiB;
    std::vector<uint32_t> sizes = {64, large, 64};
    const size_t start = 64;
    FakeStream stream(MakeStream(sizes), 512 * 1024,
                      {start + 4, start + 100, start + 3 * kMiB, start + 12 * kMiB});
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kShrink);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_EQ(r.packets[1].bufferSizeAtDecode, RoundUp64K(large));
    EXPECT_EQ(r.finalBufferSize, kDefaultSize);
}

// ANDROID_EMU_READBUF_KEEP_LARGE=1: twice the packet, kept.
TEST(ReadBuffer, KeepModeIsTheOldBehaviour) {
    const uint32_t large = 20 * kMiB;
    std::vector<uint32_t> sizes = {64, large, 64, 64};
    FakeStream stream(MakeStream(sizes), 256 * 1024);
    ReadBuffer readBuf(kDefaultSize, ReadBuffer::LargePackets::kKeep);
    const auto r = RunLoop(readBuf, stream, sizes.size());
    EXPECT_TRUE(r.contentsOk);
    ASSERT_EQ(r.packets.size(), sizes.size());
    EXPECT_GE(r.packets[1].bufferSizeAtDecode, 2 * size_t(large) - kDefaultSize);
    EXPECT_EQ(r.finalBufferSize, r.packets[1].bufferSizeAtDecode);
}

}  // namespace
}  // namespace host
}  // namespace gfxstream
