/*
* Copyright (C) 2011 The Android Open Source Project
*
* Licensed under the Apache License, Version 2.0 (the "License");
* you may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
* http://www.apache.org/licenses/LICENSE-2.0
*
* Unless required by applicable law or agreed to in writing, software
* distributed under the License is distributed on an "AS IS" BASIS,
* WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
* See the License for the specific language governing permissions and
* limitations under the License.
*/
#pragma once

#include "render-utils/stream.h"
#include "gfxstream/host/iostream.h"

namespace gfxstream {
namespace host {

// MAS local (ModAVD/ModAVD#254): buffer growth for large packets.
//
// Up to kLargePacketThreshold the buffer grows as before (to at least twice
// the packet and twice its old size) and keeps that size. A packet that needs
// more gets a buffer just big enough for it (rounded up to 64 KiB) instead of
// twice its size, and once it has been consumed the buffer goes back to the
// size it had before (the next getData() whose data fits in that size).
// A 123 MB vkCreatePipelineCache packet used to leave a 246 MB buffer behind
// for the life of the render thread.
//
// ANDROID_EMU_READBUF_KEEP_LARGE=1 restores the old growth (twice, never
// shrinks).
class ReadBuffer {
public:
    static constexpr size_t kLargePacketThreshold = 8 * 1024 * 1024;
    static constexpr size_t kLargePacketRounding = 64 * 1024;

    enum class LargePackets {
        kFromEnvironment,  // shrink, unless ANDROID_EMU_READBUF_KEEP_LARGE=1
        kShrink,
        kKeep,  // old behaviour
    };

    explicit ReadBuffer(size_t bufSize, LargePackets largePackets = LargePackets::kFromEnvironment);
    ~ReadBuffer();

    void setNeededFreeTailSize(size_t size);
    // Gets fresh data from the stream. Moves the unconsumed data (to the
    // front, or into a new buffer), so pointers from buf() are only valid
    // until the next call.
    int getData(IOStream *stream, size_t minSize);
    unsigned char *buf() { return m_readPtr; } // return the next read location
    size_t validData() const { return m_validData; } // return the amount of valid data in readptr
    void consume(size_t amount); // notify that 'amount' data has been consumed;
    size_t size() const { return m_size; }  // bytes allocated

    void onLoad(gfxstream::Stream* stream);
    void onSave(gfxstream::Stream* stream);
private:
    // Moves the unconsumed data into a new buffer of |newSize| bytes.
    bool reallocate(size_t newSize);
    // The size to grow to when the buffer has to hold |needed| bytes.
    size_t growSize(size_t needed, size_t minSizeToRead);

    unsigned char *m_buf;
    unsigned char *m_readPtr;
    size_t m_size;
    size_t m_validData;

    size_t m_neededFreeTailSize = 0;

    // The size the buffer goes back to after a large packet: the initial size,
    // or what the normal growth made of it (at most kLargePacketThreshold).
    size_t m_normalSize;
    bool m_keepLarge;
};

}  // namespace host
}  // namespace gfxstream
