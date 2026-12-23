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

#include "read_buffer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <thread>

namespace gfxstream::host {
namespace {

using Burst = ReadBuffer::Burst;
constexpr size_t kBig = Burst::kLarge + 128 * 1024;
constexpr size_t kSmall = 4096;
thread_local Burst::Clock::time_point testTime{};
thread_local bool failAlloc = false;
thread_local int allocCalls = 0;

Burst::Clock::time_point now() { return testTime; }
void* allocate(size_t size) {
    ++allocCalls;
    return failAlloc ? nullptr : std::malloc(size);
}

class FakeStream : public IOStream {
public:
    FakeStream() : IOStream(0) {}
    void prepare(size_t available, unsigned char byte) {
        mAvailable = available;
        mByte = byte;
    }
    void* allocBuffer(size_t) override { return nullptr; }
    int commitBuffer(size_t) override { return -1; }
    int writeFully(const void*, size_t) override { return -1; }
    const unsigned char* readFully(void*, size_t) override { return nullptr; }
    void* getDmaForReading(uint64_t) override { return nullptr; }
    void unlockDma(uint64_t) override {}
protected:
    const unsigned char* readRaw(void* buf, size_t* length) override {
        *length = std::min(*length, mAvailable);
        if (!*length) return nullptr;
        memset(buf, mByte, *length);
        mAvailable -= *length;
        return static_cast<unsigned char*>(buf);
    }
    void onSave(gfxstream::Stream*) override {}
    unsigned char* onLoad(gfxstream::Stream*) override { return nullptr; }
private:
    size_t mAvailable = 0;
    unsigned char mByte = 0;
};

void packet(ReadBuffer& read, FakeStream& stream, size_t n, unsigned char byte) {
    stream.prepare(n, byte);
    ASSERT_EQ(read.getData(&stream, n), static_cast<int>(n));
    EXPECT_EQ(read.validData(), n);
    EXPECT_EQ(read.buf()[0], byte);
    EXPECT_EQ(read.buf()[n - 1], byte);
    read.consume(n);
}

TEST(ModavdReadBuffer, AfterOneLargePacketReturnsToNormalAndKeepsUnreadTail) {
    FakeStream stream;
    ReadBuffer read(kSmall, false, now, allocate);
    constexpr size_t payload = kBig - 64;  // leave room for payload plus read-ahead
    stream.prepare(payload + 40, 0x7d);
    ASSERT_EQ(read.getData(&stream, payload), static_cast<int>(payload + 40));
    ASSERT_GT(read.capacity(), Burst::kLarge);
    read.consume(payload);
    stream.prepare(1, 0xbd);
    ASSERT_EQ(read.getData(&stream, 41), 1);
    EXPECT_EQ(read.capacity(), kSmall);
    EXPECT_TRUE(std::all_of(read.buf(), read.buf() + 40, [](auto b) { return b == 0x7d; }));
    EXPECT_EQ(read.buf()[40], 0xbd);
}

TEST(ModavdReadBuffer, ConsecutiveLargePacketsHoldThroughShortRefillsThenExpire) {
    testTime = {};
    FakeStream stream;
    ReadBuffer read(kSmall, false, now, allocate);
    packet(read, stream, kBig, 1);
    testTime += std::chrono::milliseconds(20);
    packet(read, stream, kBig, 2);
    const auto kept = read.capacity();
    const auto calls = allocCalls;
    for (unsigned char i = 3; i < 10; ++i) {
        packet(read, stream, 32, i);
        packet(read, stream, kBig, i);
    }
    EXPECT_EQ(read.capacity(), kept);
    EXPECT_EQ(allocCalls, calls);
    testTime += Burst::kHold;
    packet(read, stream, 32, 7);
    EXPECT_EQ(read.capacity(), kSmall);
    EXPECT_EQ(allocCalls, calls + 1);
}

TEST(ModavdReadBuffer, PartialLargePacketDoesNotCountAsTwo) {
    testTime = {};
    FakeStream stream;
    ReadBuffer read(kSmall, false, now, allocate);
    stream.prepare(2048, 0x11);
    ASSERT_EQ(read.getData(&stream, kBig), 2048);
    testTime += std::chrono::milliseconds(20);
    stream.prepare(kBig - 2048, 0x22);
    ASSERT_EQ(read.getData(&stream, kBig), static_cast<int>(kBig - 2048));
    EXPECT_EQ(read.buf()[2047], 0x11);
    EXPECT_EQ(read.buf()[2048], 0x22);
    read.consume(kBig);
    packet(read, stream, 32, 0x33);
    EXPECT_EQ(read.capacity(), kSmall);
}

TEST(ModavdReadBuffer, FailedShrinkPreservesDataAndRetriesOnlyAfterHold) {
    testTime = {};
    FakeStream stream;
    ReadBuffer read(kSmall, false, now, allocate);
    constexpr size_t payload = kBig - 64;  // leave room for payload plus read-ahead
    stream.prepare(payload + 40, 0x11);
    ASSERT_EQ(read.getData(&stream, payload), static_cast<int>(payload + 40));
    read.consume(payload);
    const auto cap = read.capacity();
    const auto calls = allocCalls;
    failAlloc = true;
    stream.prepare(1, 0x12);
    const auto result = read.getData(&stream, 41);
    failAlloc = false;
    ASSERT_EQ(result, 1);
    EXPECT_EQ(read.capacity(), cap);
    EXPECT_EQ(read.buf()[39], 0x11);
    EXPECT_EQ(read.buf()[40], 0x12);
    read.consume(41);
    packet(read, stream, 32, 5);
    EXPECT_EQ(allocCalls, calls + 1);
    testTime += Burst::kHold;
    packet(read, stream, 32, 5);
    EXPECT_EQ(allocCalls, calls + 2);
    EXPECT_EQ(read.capacity(), kSmall);
}

TEST(ModavdReadBuffer, FailedGrowthPreservesPacketAndKeepModeNeverShrinks) {
    FakeStream stream;
    ReadBuffer read(kSmall, true, now, allocate);
    stream.prepare(8, 0x51);
    ASSERT_EQ(read.getData(&stream, 8), 8);
    failAlloc = true;
    const auto result = read.getData(&stream, kBig);
    failAlloc = false;
    ASSERT_EQ(result, -1);
    EXPECT_EQ(read.capacity(), kSmall);
    EXPECT_EQ(read.validData(), size_t{8});
    EXPECT_EQ(read.buf()[7], 0x51);
    stream.prepare(kBig - 8, 0x52);
    ASSERT_EQ(read.getData(&stream, kBig), static_cast<int>(kBig - 8));
    read.consume(kBig);
    const auto cap = read.capacity();
    EXPECT_EQ(cap, 2 * kBig - 8);  // legacy doubles only the unread request
    testTime += Burst::kHold;
    packet(read, stream, 4, 0x53);
    EXPECT_EQ(read.capacity(), cap);
}

TEST(ModavdReadBuffer, IndependentReadersDestroyOnSeveralThreads) {
    std::atomic<int> done{};
    auto run = [&] {
        FakeStream stream;
        ReadBuffer read(kSmall, false, now, allocate);
        stream.prepare(kBig, 1);
        if (read.getData(&stream, kBig) == static_cast<int>(kBig)) ++done;
    };
    std::thread a(run), b(run), c(run);
    a.join();
    b.join();
    c.join();
    EXPECT_EQ(done.load(), 3);
}
}  // namespace
}  // namespace gfxstream::host
