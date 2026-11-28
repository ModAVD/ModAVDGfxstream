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
#include "read_buffer.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>

#include "gfxstream/common/logging.h"
#include "gfxstream/system/System.h"
#include "gfxstream/threads/Thread.h"
#include "render-utils/memory_diagnostics.h"

namespace gfxstream {
namespace host {
namespace {

bool keepLargeFromEnvironment() {
    static const bool keep =
        gfxstream::base::getEnvironmentVariable("ANDROID_EMU_READBUF_KEEP_LARGE") == "1";
    return keep;
}

size_t roundUpLarge(size_t size) {
    const size_t r = ReadBuffer::kLargePacketRounding;
    if (size > SIZE_MAX - (r - 1)) return size;
    return (size + r - 1) / r * r;
}

}  // namespace

ReadBuffer::ReadBuffer(size_t bufsize, LargePackets largePackets, NowUs nowUs)
    : m_nowUs(nowUs ? nowUs : &gfxstream::base::getHighResTimeUs) {
    m_size = bufsize;
    m_buf = (unsigned char*)malloc(m_size);
    m_validData = 0;
    m_readPtr = m_buf;
    m_normalSize = bufsize;
    switch (largePackets) {
        case LargePackets::kFromEnvironment:
            m_keepLarge = keepLargeFromEnvironment();
            break;
        case LargePackets::kShrink:
            m_keepLarge = false;
            break;
        case LargePackets::kKeep:
            m_keepLarge = true;
            break;
    }
    MemoryDiagnostics::get().readBufferResized(static_cast<int64_t>(m_size));
}

ReadBuffer::~ReadBuffer() {
    free(m_buf);
    MemoryDiagnostics::get().readBufferResized(-static_cast<int64_t>(m_size));
}

void ReadBuffer::setNeededFreeTailSize(size_t size) {
    m_neededFreeTailSize = size;
}

bool ReadBuffer::reallocate(size_t newSize, bool shrink) {
    assert(newSize >= m_validData);
    const auto new_buf = (unsigned char*)malloc(newSize);
    if (!new_buf) {
        if (!shrink) {
            GFXSTREAM_ERROR("Failed to alloc %zu bytes for ReadBuffer\n", newSize);
            return false;
        }
        // Keep using the large buffer and try again in kLargeHoldUs, instead
        // of failing (and logging) on every getData() while memory is short.
        if (!m_shrinkFailureLogged) {
            m_shrinkFailureLogged = true;
            GFXSTREAM_WARNING("MAS: readbuf cannot alloc %zu bytes to shrink to, keeping %zu",
                              newSize, m_size);
        }
        m_holdUntilUs = m_nowUs() + kLargeHoldUs;
        return false;
    }
    // One line (rate limited) when the buffer grows past, or comes back from,
    // the large size. The unconsumed data starts with the next packet header.
    auto& diagnostics = MemoryDiagnostics::get();
    const bool grow = newSize > m_size;
    if ((grow ? newSize : m_size) > MemoryDiagnostics::kLargeBufferBytes) {
        if (grow) diagnostics.readBufferLargeGrow();
        uint32_t opcode = 0, packetSize = 0;
        if (m_validData >= 4) memcpy(&opcode, m_readPtr, 4);
        if (m_validData >= 8) memcpy(&packetSize, m_readPtr + 4, 4);
        uint64_t suppressed = 0;
        if (diagnostics.takeLargeBufferLine(&suppressed)) {
            GFXSTREAM_INFO(
                "MAS: readbuf %s tid=%lu opcode=%u packetBytes=%u size=%zu->%zu valid=%zu "
                "suppressed=%llu",
                grow ? "grow" : "shrink", gfxstream::base::getCurrentThreadId(), opcode,
                packetSize, m_size, newSize, m_validData,
                static_cast<unsigned long long>(suppressed));
        }
    }
    memcpy(new_buf, m_readPtr, m_validData);
    free(m_buf);
    diagnostics.readBufferResized(static_cast<int64_t>(newSize) - static_cast<int64_t>(m_size));
    m_buf = new_buf;
    m_readPtr = m_buf;
    m_size = newSize;
    return true;
}

size_t ReadBuffer::growSize(size_t needed, size_t minSizeToRead, bool* normal) {
    *normal = false;
    // The old rule: make sure we can fit at least two of the requested
    // packets into the new buffer to minimize the reallocations and
    // memmove()-ing stuff around.
    size_t doubled = std::max(2 * minSizeToRead + m_validData, 2 * m_size);
    if (minSizeToRead > SIZE_MAX / 4 || m_size > SIZE_MAX / 2) {  // overflow check
        doubled = needed;
    }
    doubled = std::max(doubled, needed);
    if (m_keepLarge) {
        return doubled;
    }
    if (doubled <= kLargePacketThreshold) {
        *normal = true;
        return doubled;
    }
    if (needed <= kLargePacketThreshold) {
        *normal = true;
        return kLargePacketThreshold;
    }
    // A large packet: just enough for it. m_normalSize stays, the buffer goes
    // back to it once the packet has been consumed.
    return roundUpLarge(needed);
}

void ReadBuffer::noteLargePacket() {
    const uint64_t now = m_nowUs();
    if (m_haveLastLarge && now - m_lastLargeUs < kLargeHoldUs) {
        m_holdUntilUs = now + kLargeHoldUs;
    }
    m_haveLastLarge = true;
    m_lastLargeUs = now;
}

bool ReadBuffer::holdingLarge() {
    if (!m_holdUntilUs) return false;
    if (m_nowUs() < m_holdUntilUs) return true;
    m_holdUntilUs = 0;
    return false;
}

int ReadBuffer::getData(IOStream* stream, size_t minSize) {
    assert(stream);
    assert(minSize > m_validData);

    const size_t minSizeToRead = minSize - m_validData;
    const size_t neededFreeTailThisTime =
        std::max(minSizeToRead,
                 m_neededFreeTailSize);
    // What the buffer has to hold: the unconsumed data plus the free tail.
    const size_t needed = m_validData + neededFreeTailThisTime;
    if (needed < m_validData) {
        GFXSTREAM_ERROR("ReadBuffer: size overflow (%zu + %zu)\n", m_validData,
                        neededFreeTailThisTime);
        return -1;
    }

    // A large packet at the read pointer. The decoders consume nothing while
    // the packet at the read pointer is incomplete, so the calls for the rest
    // of a packet that arrives in pieces do not count as packets of their own.
    if (!m_keepLarge && needed > kLargePacketThreshold && !m_largeInProgress) {
        m_largeInProgress = true;
        noteLargePacket();
    }

    // Give back a buffer that was grown for a large packet, unless large
    // packets keep coming (holdingLarge()). Everything before m_readPtr has
    // been consumed, so the large packet is done with as soon as the data
    // still needed fits in the normal size. Decoders must not keep pointers
    // into the buffer once getData() is called: the unconsumed data has
    // always been moved further down (memmove to the front, or into a new
    // buffer), and here the old buffer is also freed.
    if (!m_keepLarge && m_size > m_normalSize && !holdingLarge()) {
        size_t target = 0;
        bool normal = true;
        if (needed <= m_normalSize) {
            target = m_normalSize;
        } else if (needed <= kLargePacketThreshold) {
            // A medium packet right after the large one: the size the normal
            // growth would give it.
            target = std::min(kLargePacketThreshold, std::max(2 * needed, 2 * m_normalSize));
        } else if (m_size / 2 >= roundUpLarge(needed)) {
            // Still a large packet, but much smaller than the buffer.
            target = roundUpLarge(needed);
            normal = false;
        }
        // On failure the large buffer is kept and used as it is.
        if (target && target < m_size && reallocate(target, /*shrink=*/true) && normal) {
            m_normalSize = target;
        }
    }

    size_t maxSizeToRead;
    const size_t freeTailSize = m_buf + m_size - (m_readPtr + m_validData);
    if (freeTailSize >= neededFreeTailThisTime) {
        maxSizeToRead = freeTailSize;
    } else {
        if (m_size >= needed) {
            // There's some gap in the beginning, if we move the data over it
            // that's going to be enough.
            memmove(m_buf, m_readPtr, m_validData);
        } else {
            // Not enough space even with moving, reallocate.
            bool normal = false;
            const size_t target = growSize(needed, minSizeToRead, &normal);
            if (!reallocate(target, /*shrink=*/false)) {
                return -1;
            }
            if (normal) {
                m_normalSize = target;
            }
        }
        // We can read more now, let's request it in case all data is ready
        // for reading.
        maxSizeToRead = m_size - m_validData;
        m_readPtr = m_buf;
    }

    // get fresh data into the buffer;
    size_t readTotal = 0;
    do {
        const size_t readNow = stream->read(m_readPtr + m_validData,
                                            maxSizeToRead - readTotal);

        if (!readNow) {
            if (readTotal > 0) {
                return readTotal;
            } else {
                return -1;
            }
        }
        readTotal += readNow;
        m_validData += readNow;
    } while (readTotal < minSizeToRead);

    return readTotal;
}

void ReadBuffer::consume(size_t amount) {
    assert(amount <= m_validData);
    m_validData -= amount;
    m_readPtr += amount;
    m_largeInProgress = false;
}

void ReadBuffer::onSave(gfxstream::Stream* stream) {
    stream->putBe32(m_size);
    stream->putBe32(m_validData);
    stream->write(m_readPtr, m_validData);
}

void ReadBuffer::onLoad(gfxstream::Stream* stream) {
    const auto size = stream->getBe32();
    if (size > m_size) {
        MemoryDiagnostics::get().readBufferResized(static_cast<int64_t>(size) -
                                                   static_cast<int64_t>(m_size));
        m_size = size;
        free(m_buf);
        m_buf = (unsigned char*)malloc(m_size);
    }
    m_readPtr = m_buf;
    m_validData = stream->getBe32();
    assert(m_validData <= m_size);
    stream->read(m_readPtr, m_validData);
}

}  // namespace host
}  // namespace gfxstream
