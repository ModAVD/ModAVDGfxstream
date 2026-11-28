// Copyright 2020 The Android Open Source Project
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

#include <gmock/gmock.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <thread>
#include <vector>

#include "gfxstream/host/astc_cpu_decompressor.h"

namespace gfxstream {
namespace host {
namespace vk {
namespace {

using ::testing::ElementsAreArray;
using ::testing::NotNull;

// 16x16 checkerboard pattern, compressed with 8x8 block size.
const uint8_t kCheckerboard[] = {
    0x44, 0x05, 0x00, 0xfe, 0x01, 0x00, 0x00, 0x00, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa,
    0x44, 0x05, 0x00, 0xfe, 0x01, 0x00, 0x00, 0x00, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa,
    0x44, 0x05, 0x00, 0xfe, 0x01, 0x00, 0x00, 0x00, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa,
    0x44, 0x05, 0x00, 0xfe, 0x01, 0x00, 0x00, 0x00, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa};

struct Rgba {
    uint8_t r, g, b, a;
    bool operator==(const Rgba& o) const { return r == o.r && g == o.g && b == o.b && a == o.a; }
};

TEST(AstcCpuDecompressor, Decompress) {
    auto& decompressor = AstcCpuDecompressor::get();
    if (!decompressor.available()) GTEST_SKIP() << "ASTC decompressor not available";

    std::vector<Rgba> output(16 * 16);
    int32_t status = decompressor.decompress(16, 16, 8, 8, kCheckerboard, sizeof(kCheckerboard),
                                             (uint8_t*)output.data());
    EXPECT_EQ(status, 0);

    const Rgba W = {0xFF, 0xFF, 0xFF, 0xFF};
    const Rgba B = {0, 0, 0, 0xFF};

    std::vector<Rgba> expected = {
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 0
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 1
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 2
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 3
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 4
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 5
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 6
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 7
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 8
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 9
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 10
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 11
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 12
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 13
        W, B, W, B, W, B, W, B, W, B, W, B, W, B, W, B,  // 14
        B, W, B, W, B, W, B, W, B, W, B, W, B, W, B, W,  // 15
    };

    ASSERT_THAT(output, ElementsAreArray(expected));
}

TEST(AstcCpuDecompressor, getStatusStringAlwaysNonNull) {
    EXPECT_THAT(AstcCpuDecompressor::get().getStatusString(-10000), NotNull());
}

// MAS local (ModAVD/ModAVD#254): decoder context eviction.

using Clock = std::chrono::steady_clock;

std::vector<Rgba> ExpectedCheckerboard() {
    std::vector<Rgba> out;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            out.push_back((x + y) % 2 ? Rgba{0, 0, 0, 0xFF} : Rgba{0xFF, 0xFF, 0xFF, 0xFF});
        }
    }
    return out;
}

// Decodes the checkerboard (8x8 blocks) and checks it.
void DecodeCheckerboard(AstcCpuDecompressor& decompressor) {
    std::vector<Rgba> output(16 * 16);
    ASSERT_EQ(decompressor.decompress(16, 16, 8, 8, kCheckerboard, sizeof(kCheckerboard),
                                      (uint8_t*)output.data()),
              0);
    ASSERT_THAT(output, ElementsAreArray(ExpectedCheckerboard()));
}

// Decodes a 16x16 image of zero blocks with the given block size; only the
// context matters here, not the result.
int32_t DecodeZeros(AstcCpuDecompressor& decompressor, uint32_t bw, uint32_t bh) {
    const size_t blocks = ((16 + bw - 1) / bw) * ((16 + bh - 1) / bh);
    std::vector<uint8_t> data(blocks * 16, 0);
    std::vector<Rgba> output(16 * 16);
    return decompressor.decompress(16, 16, bw, bh, data.data(), data.size(),
                                   (uint8_t*)output.data());
}

Clock::time_point gFakeNow;
Clock::time_point FakeNow() { return gFakeNow; }

TEST(AstcCpuDecompressor, IdleContextsAreFreed) {
    if (!AstcCpuDecompressor::get().available()) GTEST_SKIP() << "ASTC decompressor not available";
    gFakeNow = Clock::time_point{} + std::chrono::hours(1);
    AstcCpuDecompressorOptions options;
    options.idleTimeout = std::chrono::seconds(30);
    options.backgroundEviction = false;
    options.now = &FakeNow;
    auto decompressor = AstcCpuDecompressor::create(options);
    const size_t liveBefore = AstcCpuDecompressor::liveContextCount();

    DecodeCheckerboard(*decompressor);
    EXPECT_EQ(decompressor->contextCount(), 1u);
    EXPECT_EQ(AstcCpuDecompressor::liveContextCount(), liveBefore + 1);

    gFakeNow += std::chrono::seconds(10);
    DecodeZeros(*decompressor, 4, 4);
    EXPECT_EQ(decompressor->contextCount(), 2u);
    EXPECT_EQ(decompressor->evictIdleContexts(), 0u);

    // 8x8 last used 31 s ago, 4x4 21 s ago.
    gFakeNow += std::chrono::seconds(21);
    EXPECT_EQ(decompressor->evictIdleContexts(), 1u);
    EXPECT_EQ(decompressor->contextCount(), 1u);
    EXPECT_EQ(AstcCpuDecompressor::liveContextCount(), liveBefore + 1);

    // Using a context keeps it: 4x4 used again now, so it stays.
    DecodeZeros(*decompressor, 4, 4);
    gFakeNow += std::chrono::seconds(29);
    EXPECT_EQ(decompressor->evictIdleContexts(), 0u);
    gFakeNow += std::chrono::seconds(1);
    EXPECT_EQ(decompressor->evictIdleContexts(), 1u);
    EXPECT_EQ(decompressor->contextCount(), 0u);
    EXPECT_EQ(AstcCpuDecompressor::liveContextCount(), liveBefore);

    // A freed context is rebuilt and decodes as before.
    DecodeCheckerboard(*decompressor);
    EXPECT_EQ(decompressor->contextCount(), 1u);
    decompressor.reset();
    EXPECT_EQ(AstcCpuDecompressor::liveContextCount(), liveBefore);
}

TEST(AstcCpuDecompressor, KeepAllNeverFrees) {
    if (!AstcCpuDecompressor::get().available()) GTEST_SKIP() << "ASTC decompressor not available";
    gFakeNow = Clock::time_point{} + std::chrono::hours(1);
    AstcCpuDecompressorOptions options;
    options.keepAll = true;
    options.backgroundEviction = false;
    options.now = &FakeNow;
    auto decompressor = AstcCpuDecompressor::create(options);
    DecodeCheckerboard(*decompressor);
    DecodeZeros(*decompressor, 6, 6);
    gFakeNow += std::chrono::hours(2);
    EXPECT_EQ(decompressor->evictIdleContexts(), 0u);
    EXPECT_EQ(decompressor->contextCount(), 2u);
}

// The background thread frees idle contexts by itself.
TEST(AstcCpuDecompressor, BackgroundEviction) {
    if (!AstcCpuDecompressor::get().available()) GTEST_SKIP() << "ASTC decompressor not available";
    AstcCpuDecompressorOptions options;
    options.idleTimeout = std::chrono::milliseconds(200);
    auto decompressor = AstcCpuDecompressor::create(options);
    DecodeCheckerboard(*decompressor);
    DecodeZeros(*decompressor, 5, 5);
    EXPECT_EQ(decompressor->contextCount(), 2u);
    const auto start = Clock::now();
    while (decompressor->contextCount() != 0 && Clock::now() - start < std::chrono::seconds(5)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(decompressor->contextCount(), 0u);
    EXPECT_GE(Clock::now() - start, std::chrono::milliseconds(150));
    // Still usable, and freed again.
    DecodeCheckerboard(*decompressor);
    EXPECT_EQ(decompressor->contextCount(), 1u);
    while (decompressor->contextCount() != 0 && Clock::now() - start < std::chrono::seconds(10)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(decompressor->contextCount(), 0u);
}

// Eviction never frees a context that another thread is decoding with: with
// a 1 ms timeout the background thread evicts all the time while four
// threads decode; every checkerboard must still come out right.
TEST(AstcCpuDecompressor, EvictionWhileDecoding) {
    if (!AstcCpuDecompressor::get().available()) GTEST_SKIP() << "ASTC decompressor not available";
    AstcCpuDecompressorOptions options;
    options.idleTimeout = std::chrono::milliseconds(1);
    auto decompressor = AstcCpuDecompressor::create(options);
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            const auto expected = ExpectedCheckerboard();
            for (int i = 0; i < 40; ++i) {
                std::vector<Rgba> output(16 * 16);
                if (decompressor->decompress(16, 16, 8, 8, kCheckerboard, sizeof(kCheckerboard),
                                             (uint8_t*)output.data()) != 0 ||
                    output != expected) {
                    ++bad;
                }
                DecodeZeros(*decompressor, 4 + (t + i) % 3, 4);
                if (i % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        });
    }
    for (auto& thread : threads) thread.join();
    EXPECT_EQ(bad.load(), 0);
}

// How long building a context takes, per block size (printed, not checked).
// The first decode of a block size builds its context; the second reuses it.
TEST(AstcCpuDecompressor, ContextBuildTime) {
    if (!AstcCpuDecompressor::get().available()) GTEST_SKIP() << "ASTC decompressor not available";
    AstcCpuDecompressorOptions options;
    options.keepAll = true;
    options.backgroundEviction = false;
    const std::pair<uint32_t, uint32_t> sizes[] = {{4, 4},  {5, 4},  {5, 5},   {6, 5},  {6, 6},
                                                   {8, 5},  {8, 6},  {8, 8},   {10, 5}, {10, 6},
                                                   {10, 8}, {10, 10}, {12, 10}, {12, 12}};
    for (int round = 0; round < 3; ++round) {
        auto decompressor = AstcCpuDecompressor::create(options);
        double totalMs = 0;
        for (const auto& [bw, bh] : sizes) {
            const auto t0 = Clock::now();
            DecodeZeros(*decompressor, bw, bh);
            const auto t1 = Clock::now();
            DecodeZeros(*decompressor, bw, bh);
            const auto t2 = Clock::now();
            const double build = std::chrono::duration<double, std::milli>(t1 - t0).count();
            const double reuse = std::chrono::duration<double, std::milli>(t2 - t1).count();
            totalMs += build - reuse;
            printf("round %d %2ux%-2u first %.2f ms, cached %.3f ms\n", round, bw, bh, build, reuse);
        }
        printf("round %d: building all %zu contexts: %.1f ms\n", round, std::size(sizes), totalMs);
    }
}

}  // namespace
}  // namespace vk
}  // namespace host
}  // namespace gfxstream