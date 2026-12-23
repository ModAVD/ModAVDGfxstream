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

#include "gfxstream/StreamMemoryStats.h"
#include "render-utils/stream.h"
#include "gfxstream/host/iostream.h"

namespace gfxstream {
namespace host {

class ReadBuffer {
public:
    using Burst = base::LargeStreamBurst;
    using Allocate = void* (*)(size_t);  // malloc-compatible; injectable for OOM tests.

    explicit ReadBuffer(size_t bufSize,
                        bool keepLarge = base::streamMemoryOption("ANDROID_EMU_READBUF_KEEP_LARGE"),
                        Burst::Now now = Burst::Clock::now, Allocate allocate = std::malloc);
    ~ReadBuffer();
    ReadBuffer(const ReadBuffer&) = delete;
    ReadBuffer& operator=(const ReadBuffer&) = delete;

    void setNeededFreeTailSize(size_t size);
    int getData(IOStream *stream, size_t minSize); // get fresh data from the stream
    unsigned char *buf() { return m_readPtr; } // return the next read location
    size_t capacity() const { return m_size; }
    size_t validData() const { return m_validData; } // return the amount of valid data in readptr
    void consume(size_t amount); // notify that 'amount' data has been consumed;

    void onLoad(gfxstream::Stream* stream);
    void onSave(gfxstream::Stream* stream);
private:
    bool resize(size_t size);

    size_t m_normalSize;
    const bool m_keepLarge;
    const Burst::Now m_now;
    const Allocate m_allocate;
    base::StreamMemoryStats* const m_stats;
    Burst m_burst;
    Burst::Clock::time_point m_retryShrink = Burst::Clock::time_point::min();
    bool m_shrinkWarning = false;
    bool m_countedLarge = false;
    unsigned char* m_buf = nullptr;
    unsigned char* m_readPtr = nullptr;
    size_t m_size = 0;
    size_t m_validData = 0;

    size_t m_neededFreeTailSize = 0;
};

}  // namespace host
}  // namespace gfxstream
