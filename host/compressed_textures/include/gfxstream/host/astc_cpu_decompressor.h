// Copyright 2022 The Android Open Source Project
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

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <cstdint>

namespace gfxstream {
namespace host {
namespace vk {

// MAS local (ModAVD/ModAVD#254): the decoder contexts (one per ASTC block
// size, about 32 MB each) used to be kept until the emulator exits, up to
// about 400 MB. They are now freed after they have not been used for a while.
struct AstcCpuDecompressorOptions {
    // A context unused for this long is freed (rebuilt on the next use).
    std::chrono::milliseconds idleTimeout = std::chrono::seconds(30);
    // Never free contexts. The global instance sets this with
    // ANDROID_EMU_ASTC_CTX_KEEP_ALL=1.
    bool keepAll = false;
    // Free idle contexts from a thread of its own. Tests turn this off and
    // call evictIdleContexts() themselves.
    bool backgroundEviction = true;
    // Clock for the idle times (std::chrono::steady_clock::now if null).
    // Only for tests without background eviction.
    std::chrono::steady_clock::time_point (*now)() = nullptr;
};

// This class is responsible for decompressing ASTC textures on the CPU.
// This class is thread-safe and all its methods can be called by any thread.
class AstcCpuDecompressor {
   public:
    // Returns the global singleton instance of this class.
    static AstcCpuDecompressor& get();

    // A separate instance (tests).
    static std::unique_ptr<AstcCpuDecompressor> create(const AstcCpuDecompressorOptions& options);

    // Decoder contexts alive in all instances. Does not create the global
    // instance.
    static size_t liveContextCount();

    virtual ~AstcCpuDecompressor() = default;

    // Decoder contexts this instance holds.
    virtual size_t contextCount() const = 0;

    // Frees the contexts that have been idle for the idle timeout (unless
    // keepAll). Returns how many were freed.
    virtual size_t evictIdleContexts() = 0;

    // Whether the ASTC decompressor is available. Reasons why it may not be available include:
    //   - It wasn't compiled on this platform.
    //   - The CPU doesn't support AVX2 instructions.
    // If this returns false, decompress() will fail.
    virtual bool available() const = 0;

    // Decompress an ASTC texture.
    //
    // imgWidth, imgHeight: width and height of the texture, in texels.
    // blockWidth, blockHeight: ASTC encoding block size.
    // astData: pointer to the ASTC data to decompress
    // astcDataLength: size of astData
    // output: where to white the decompressed output. This buffer must be able to hold at least
    //         imgWidth * imgHeight * 4 bytes.
    //
    // Returns 0 on success, or a non-zero status code on error. Use getStatusString() to convert
    // this status code to an error string.
    virtual int32_t decompress(uint32_t imgWidth, uint32_t imgHeight, uint32_t blockWidth,
                               uint32_t blockHeight, const uint8_t* astcData,
                               size_t astcDataLength, uint8_t* output) = 0;

    // Returns an error string for a given status code. Will always return non-null.
    virtual const char* getStatusString(int32_t statusCode) const = 0;
};

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
