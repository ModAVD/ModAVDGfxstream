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
#include <string.h>

#include <algorithm>
#include <ctime>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

#include "gfxstream/common/logging.h"

namespace gfxstream {
namespace host {

namespace {

constexpr size_t kMaxCapacity = INT_MAX;
constexpr size_t kLargeGranularity = 64 * 1024;

size_t doubleBelow(size_t n, size_t cap) {
    return n <= cap / 2 ? n * 2 : cap;
}

void maybeReportMemory(base::StreamMemoryStats& stats) {
    if (!stats.claimReport(base::StreamMemoryStats::Clock::now())) return;
    using Kind = base::StreamMemoryClass;
    const auto& read = stats.counter(Kind::ReadBuffer);
    const auto& streams = stats.counter(Kind::VulkanPool);
    const auto& commands = stats.counter(Kind::CommandPool);
    const auto& other = stats.counter(Kind::OtherPool);
    const auto& vkMemory = stats.counter(Kind::VkMemory);
    const auto commandBytes = commands.bytes();
    std::string commit = "-";
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX usage{};
    usage.cb = sizeof(usage);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                               reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&usage), sizeof(usage))) {
        commit = std::to_string(usage.PrivateUsage);
    }
#endif
    // Relaxed atomics give an observational snapshot, not a synchronization point.
    GFXSTREAM_WARNING(
        "MAS: memory readBufBytes=%llu readBufLargeGrows=%llu vkPoolBytes=%llu "
        "commandPoolBytes=%llu vkPoolLargeAllocs=%llu otherPoolBytes=%llu "
        "vkAllocBytes=%llu privateCommitBytes=%s wallEpochSeconds=%lld",
        static_cast<unsigned long long>(read.bytes()),
        static_cast<unsigned long long>(read.largeAllocations()),
        static_cast<unsigned long long>(streams.bytes() + commandBytes),
        static_cast<unsigned long long>(commandBytes),
        static_cast<unsigned long long>(streams.largeAllocations() + commands.largeAllocations()),
        static_cast<unsigned long long>(other.bytes()), static_cast<unsigned long long>(vkMemory.bytes()),
        commit.c_str(), static_cast<long long>(std::time(nullptr)));
}

}  // namespace

ReadBuffer::ReadBuffer(size_t bufsize, bool keepLarge, Burst::Now now, Allocate allocate)
    : m_normalSize(std::clamp<size_t>(bufsize, 1, kMaxCapacity)),
      m_keepLarge(keepLarge),
      m_now(now),
      m_allocate(allocate),
      m_stats(base::enabledStreamMemoryStats()) {
    resize(m_normalSize);
}

ReadBuffer::~ReadBuffer() {
    if (m_stats && m_size) m_stats->counter(base::StreamMemoryClass::ReadBuffer).remove(m_size);
    free(m_buf);
}

bool ReadBuffer::resize(size_t size) {
    auto* next = static_cast<unsigned char*>(m_allocate(size));
    if (!next) return false;
    if (m_validData) memcpy(next, m_readPtr, m_validData);
    if (m_stats) {
        auto& counter = m_stats->counter(base::StreamMemoryClass::ReadBuffer);
        if (m_size) counter.remove(m_size);
        counter.add(size, size > m_size && size > Burst::kLarge);
    }
    free(m_buf);
    m_buf = m_readPtr = next;
    m_size = size;
    return true;
}

void ReadBuffer::setNeededFreeTailSize(size_t size) {
    m_neededFreeTailSize = size;
}

int ReadBuffer::getData(IOStream* stream, size_t minSize) {
    assert(stream);
    assert(minSize > m_validData);
    const size_t minSizeToRead = minSize - m_validData;
    const size_t tail = std::max(minSizeToRead, m_neededFreeTailSize);
    if (m_validData > kMaxCapacity || tail > kMaxCapacity - m_validData) return -1;
    const size_t required = m_validData + tail;

    // getData has always been allowed to move the unconsumed bytes. It is the
    // only place where we shrink -- never while a decoder holds a packet pointer.
    const size_t normalLimit = m_keepLarge ? kMaxCapacity : std::max(Burst::kLarge, m_normalSize);
    const bool large = required > normalLimit;
    size_t normalTarget = m_normalSize;
    if (!large && required > normalTarget) {
        // The opt-out also keeps the legacy growth basis: twice the unread
        // request, plus the bytes already in the buffer (not twice those bytes).
        const size_t growth = m_keepLarge
            ? m_validData + doubleBelow(minSizeToRead, kMaxCapacity - m_validData)
            : doubleBelow(required, normalLimit);
        normalTarget = std::max({required, doubleBelow(m_normalSize, normalLimit), growth});
    }
    const size_t target = large
        ? std::min(kMaxCapacity, (required + kLargeGranularity - 1) & ~(kLargeGranularity - 1))
        : normalTarget;

    auto now = Burst::Clock::time_point::min();
    if (!m_keepLarge && (large || m_size > m_normalSize)) now = m_now();
    if (large && !m_countedLarge) {
        m_burst.note(now);
        m_countedLarge = true;
    }
    if (required > m_size) {
        // Grow is required to make progress; unlike a failed shrink, report failure.
        if (!resize(target)) {
            GFXSTREAM_ERROR("Failed to alloc %zu bytes for ReadBuffer", target);
            return -1;
        }
    } else if (!m_keepLarge && m_size > m_normalSize && !m_burst.holding(now) &&
               now >= m_retryShrink && target < m_size && (!large || required <= m_size / 2)) {
        if (!resize(target)) {
            m_retryShrink = now + Burst::kHold;
            if (!m_shrinkWarning) {
                m_shrinkWarning = true;
                GFXSTREAM_WARNING("ReadBuffer shrink to %zu bytes deferred", target);
            }
        }
    }
    if (!large && normalTarget <= m_size) m_normalSize = normalTarget;
    if (m_stats) maybeReportMemory(*m_stats);

    // The full capacity can fit required, but the usable tail may not; compact
    // the unconsumed bytes only when we need to.
    size_t freeTail = m_size - static_cast<size_t>(m_readPtr - m_buf) - m_validData;
    if (freeTail < tail) {
        memmove(m_buf, m_readPtr, m_validData);
        m_readPtr = m_buf;
        freeTail = m_size - m_validData;
    }

    size_t readTotal = 0;
    do {
        const size_t readNow = stream->read(m_readPtr + m_validData, freeTail - readTotal);
        if (!readNow) return readTotal ? static_cast<int>(readTotal) : -1;
        readTotal += readNow;
        m_validData += readNow;
    } while (readTotal < minSizeToRead);
    return static_cast<int>(readTotal);
}

void ReadBuffer::consume(size_t amount) {
    assert(amount <= m_validData);
    if (!amount) return;
    m_countedLarge = false;
    m_validData -= amount;
    m_readPtr += amount;
}

void ReadBuffer::onSave(gfxstream::Stream* stream) {
    stream->putBe32(m_size);
    stream->putBe32(m_validData);
    stream->write(m_readPtr, m_validData);
}

void ReadBuffer::onLoad(gfxstream::Stream* stream) {
    const auto size = stream->getBe32();
    const size_t valid = stream->getBe32();
    m_validData = 0;
    if (valid > size || size > kMaxCapacity || (size > m_size && !resize(size))) {
        stream->addError("ReadBuffer::onLoad: invalid or unavailable buffer capacity");
        return;
    }
    m_readPtr = m_buf;
    m_validData = valid;
    m_countedLarge = false;
    if (m_buf == nullptr || m_validData > m_size) {
        GFXSTREAM_ERROR("ReadBuffer::onLoad: invalid m_validData=%zu m_size=%zu\n",
                        m_validData, m_size);
        m_validData = 0;
        stream->addError("ReadBuffer::onLoad: invalid buffer metadata");
        return;
    }
    const ssize_t bytesRead = stream->read(m_readPtr, m_validData);
    if (bytesRead != static_cast<ssize_t>(m_validData)) {
        m_validData = 0;
        stream->addError("ReadBuffer::onLoad: truncated payload");
    }
}

}  // namespace host
}  // namespace gfxstream
