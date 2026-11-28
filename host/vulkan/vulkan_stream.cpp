// Copyright (C) 2018 The Android Open Source Project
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
#include "vulkan_stream.h"

#include <inttypes.h>

#include <vector>

#include "gfxstream/host/iostream.h"
#include "gfxstream/BumpPool.h"
#include "gfxstream/common/logging.h"
#include "gfxstream/threads/Thread.h"
#include "render-utils/memory_diagnostics.h"

namespace gfxstream {
namespace host {
namespace vk {

VulkanStream::VulkanStream(IOStream* stream, const gfxstream::host::FeatureSet& features) : mStream(stream) {
    unsetHandleMapping();

    if (features.VulkanNullOptionalStrings.enabled()) {
        mFeatureBits |= VULKAN_STREAM_FEATURE_NULL_OPTIONAL_STRINGS_BIT;
    }
    if (features.VulkanIgnoredHandles.enabled()) {
        mFeatureBits |= VULKAN_STREAM_FEATURE_IGNORED_HANDLES_BIT;
    }
    if (features.VulkanShaderFloat16Int8.enabled()) {
        mFeatureBits |= VULKAN_STREAM_FEATURE_SHADER_FLOAT16_INT8_BIT;
    }
    mCountedPoolBytes = mPool.heldBytes();
    host::MemoryDiagnostics::get().vkPoolResized(static_cast<int64_t>(mCountedPoolBytes));
}

VulkanStream::~VulkanStream() {
    host::MemoryDiagnostics::get().vkPoolResized(-static_cast<int64_t>(mCountedPoolBytes));
}

void VulkanStream::setStream(IOStream* stream) { mStream = stream; }

bool VulkanStream::valid() { return true; }

void VulkanStream::alloc(void** ptrAddr, size_t bytes) {
    if (!bytes) {
        *ptrAddr = nullptr;
        return;
    }

    *ptrAddr = mPool.alloc(bytes);

    if (!*ptrAddr) {
        GFXSTREAM_FATAL("Alloc failed. Wanted size: %zu", bytes);
    }
}

void VulkanStream::loadStringInPlace(char** forOutput) {
    size_t len = getBe32();

    alloc((void**)forOutput, len + 1);

    memset(*forOutput, 0x0, len + 1);

    if (len > 0) read(*forOutput, len);
}

void VulkanStream::loadStringArrayInPlace(char*** forOutput) {
    size_t count = getBe32();

    if (!count) {
        *forOutput = nullptr;
        return;
    }

    alloc((void**)forOutput, count * sizeof(char*));

    char** stringsForOutput = *forOutput;

    for (size_t i = 0; i < count; i++) {
        loadStringInPlace(stringsForOutput + i);
    }
}

void VulkanStream::loadStringInPlaceWithStreamPtr(char** forOutput, uint8_t** streamPtr) {
    uint32_t len;
    memcpy(&len, *streamPtr, sizeof(uint32_t));
    *streamPtr += sizeof(uint32_t);
    gfxstream::Stream::fromBe32((uint8_t*)&len);

    if (len == UINT32_MAX) {
        GFXSTREAM_FATAL("VulkanStream can't allocate UINT32_MAX bytes");
    }

    alloc((void**)forOutput, len + 1);

    if (len > 0) {
        memcpy(*forOutput, *streamPtr, len);
        *streamPtr += len;
    }
    (*forOutput)[len] = 0;
}

void VulkanStream::loadStringArrayInPlaceWithStreamPtr(char*** forOutput, uint8_t** streamPtr) {
    uint32_t count;
    memcpy(&count, *streamPtr, sizeof(uint32_t));
    *streamPtr += sizeof(uint32_t);
    gfxstream::Stream::fromBe32((uint8_t*)&count);

    if (!count) {
        *forOutput = nullptr;
        return;
    }

    alloc((void**)forOutput, count * sizeof(char*));

    char** stringsForOutput = *forOutput;

    for (size_t i = 0; i < count; i++) {
        loadStringInPlaceWithStreamPtr(stringsForOutput + i, streamPtr);
    }
}

ssize_t VulkanStream::read(void* buffer, size_t size) {
    commitWrite();
    if (!mStream->readFully(buffer, size)) {
        GFXSTREAM_FATAL("Could not read back %zu bytes", size);
    }
    return size;
}

size_t VulkanStream::remainingWriteBufferSize() const { return mWriteBuffer.size() - mWritePos; }

ssize_t VulkanStream::bufferedWrite(const void* buffer, size_t size) {
    if (size > remainingWriteBufferSize()) {
        mWriteBuffer.resize((mWritePos + size) << 1);
    }
    memcpy(mWriteBuffer.data() + mWritePos, buffer, size);
    mWritePos += size;
    return size;
}

ssize_t VulkanStream::write(const void* buffer, size_t size) { return bufferedWrite(buffer, size); }

void VulkanStream::commitWrite() {
    if (!valid()) {
        GFXSTREAM_FATAL("Tried to commit write to vulkan pipe with invalid pipe!");
    }

    int written = mStream->writeFully(mWriteBuffer.data(), mWritePos);
    if (written) {
        GFXSTREAM_FATAL("Did not write exactly %zu bytes!", mWritePos);
    }
    mWritePos = 0;
}

// MAS local (ModAVD/ModAVD#254): counts the pool storage and allocations that
// went past the pool, and logs (rate limited) when either is over 8 MB, with
// the opcode of the packet that was just decoded.
void VulkanStream::clearPool() {
    const size_t before = mPool.storageBytes();
    const size_t largeAllocs = mPool.largeAllocsThisGeneration();
    const size_t largeBytes = mPool.largeBytesThisGeneration();
    mPool.freeAll();
    const size_t after = mPool.storageBytes();
    accountPool();
    if (after == before && !largeAllocs) return;

    auto& diagnostics = host::MemoryDiagnostics::get();
    for (size_t i = 0; i < largeAllocs; ++i) diagnostics.vkPoolLargeAlloc();
    const bool bigStorage = after > before && after > host::MemoryDiagnostics::kLargeBufferBytes;
    if (!bigStorage && !largeAllocs) return;
    uint64_t suppressed = 0;
    if (diagnostics.takeLargeBufferLine(&suppressed)) {
        GFXSTREAM_INFO(
            "MAS: vk-pool %s tid=%lu opcode=%u storage=%zu->%zu largeAllocs=%zu largeBytes=%zu "
            "kept=%zu suppressed=%llu",
            bigStorage ? "grow" : "large-alloc", gfxstream::base::getCurrentThreadId(), mOpcode,
            before, after, largeAllocs, largeBytes, mPool.spareBytes(),
            static_cast<unsigned long long>(suppressed));
    }
}

// The pool's storage and kept large block in the statistics, as they are now.
void VulkanStream::accountPool() {
    const size_t held = mPool.heldBytes();
    if (held == mCountedPoolBytes) return;
    host::MemoryDiagnostics::get().vkPoolResized(static_cast<int64_t>(held) -
                                                 static_cast<int64_t>(mCountedPoolBytes));
    mCountedPoolBytes = held;
}

void VulkanStream::setOpcode(uint32_t opcode) { mOpcode = opcode; }

void VulkanStream::setHandleMapping(VulkanHandleMapping* mapping) {
    mCurrentHandleMapping = mapping;
}

void VulkanStream::unsetHandleMapping() { mCurrentHandleMapping = &mDefaultHandleMapping; }

VulkanHandleMapping* VulkanStream::handleMapping() const { return mCurrentHandleMapping; }

uint32_t VulkanStream::getFeatureBits() const { return mFeatureBits; }

gfxstream::base::BumpPool* VulkanStream::pool() { return &mPool; }

VulkanMemReadingStream::VulkanMemReadingStream(uint8_t* start, const gfxstream::host::FeatureSet& features)
    : VulkanStream(nullptr, features), mStart(start) {}

VulkanMemReadingStream::~VulkanMemReadingStream() {}

void VulkanMemReadingStream::setBuf(uint8_t* buf) {
    mStart = buf;
    mReadPos = 0;
}

uint8_t* VulkanMemReadingStream::getBuf() { return mStart; }

void VulkanMemReadingStream::setReadPos(uintptr_t pos) { mReadPos = pos; }

ssize_t VulkanMemReadingStream::read(void* buffer, size_t size) {
    memcpy(buffer, mStart + mReadPos, size);
    mReadPos += size;
    return size;
}

ssize_t VulkanMemReadingStream::write(const void* buffer, size_t size) {
    GFXSTREAM_FATAL("VulkanMemReadingStream does not support writing");
    return -1;
}

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
