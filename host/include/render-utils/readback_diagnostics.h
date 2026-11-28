// Copyright 2026 Ji Mao Cai
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <time.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <optional>
#include <vector>

#include "gfxstream/common/logging.h"
#include "render-utils/memory_diagnostics.h"

namespace gfxstream {
namespace host {

// Counts requested/read-back bytes, never driver allocations or leaked bytes.
// HostFrame counts callback submissions, not reads by a shared-memory consumer.
// HostFrameMap / HostFrameCopy are the two halves of handing a frame to that
// consumer (ReadbackWorkerGl::getPixels): mapping the PBO, which waits for the
// GPU readback, and the memcpy out of it plus the unmap.
enum class ReadbackSource {
    Guest,
    GuestDma,
    HostScreenshot,
    HostQuery,
    HostFrame,
    GlPixels,
    GlScaled,
    HostFrameMap,
    HostFrameCopy,
    Count
};
enum class ReadbackOutcome { Returned, Failed };
enum class DiagnosticEvent {
    CleanupDeferred,
    CleanupRecovered,
    CleanupAbandoned,
    DmaMissingFramebuffer,
    EglContextCpuOnly,
    EglContextRestoreFailed,
    Count
};

class ReadbackDiagnostics {
   public:
    using Clock = std::chrono::steady_clock;
    using Now = Clock::time_point (*)();
    explicit ReadbackDiagnostics(Now now = Clock::now)
        : mNow(now), mLastLog(now() - std::chrono::minutes(1)) {}

    static ReadbackDiagnostics& get() {
        static ReadbackDiagnostics diagnostics;
        return diagnostics;
    }

    void readback(ReadbackSource source, int width, int height, uint64_t bytes, uint64_t elapsedUs,
                  ReadbackOutcome outcome, uint32_t handle = 0, uint64_t puid = 0) {
        bool logFailure = false;
        uint64_t failures = 0;
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            auto& row = mReadbacks[static_cast<size_t>(source)];
            ++row.calls;
            row.bytes += bytes;
            row.elapsedUs += elapsedUs;
            row.maxUs = std::max(row.maxUs, elapsedUs);
            ++row.minuteCalls;
            row.minuteMaxUs = std::max(row.minuteMaxUs, elapsedUs);
            for (size_t i = 0; i < kOverUs.size(); ++i) {
                row.minuteOver[i] += elapsedUs > kOverUs[i];
            }
            row.width = width;
            row.height = height;
            row.handle = handle;
            row.puid = puid;
            if (outcome == ReadbackOutcome::Failed) {
                failures = ++row.failures;
                logFailure = row.failureDetails.take(mNow());
            }
            summary = snapshotLocked();
        }
        // Logging callbacks must be free to query/update diagnostics themselves.
        // Only the first three failures per source per minute get detailed logs.
        if (logFailure) {
            GFXSTREAM_ERROR(
                "MAS: readback failed source=%s size=%dx%d bytes=%llu elapsedUs=%llu "
                "cb=%u puid=%llu failures=%llu",
                name(source), width, height, static_cast<unsigned long long>(bytes),
                static_cast<unsigned long long>(elapsedUs), handle,
                static_cast<unsigned long long>(puid), static_cast<unsigned long long>(failures));
        }
        logSummary(summary);
    }

    // Called for every frame the guest posts (FrameBuffer::postImpl). The
    // intervals between posts go into the per-minute post-interval line. A
    // long interval is either a stall or a still screen (nothing posted).
    void framePosted() {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            const auto now = mNow();
            if (mHavePost) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    now - mLastPost)
                                    .count();
                if (mPostIntervalsUs.size() < kMaxPostIntervals) {
                    mPostIntervalsUs.push_back(
                        static_cast<uint32_t>(std::clamp<int64_t>(us, 0, UINT32_MAX)));
                } else {
                    ++mPostIntervalsDropped;
                }
            }
            mHavePost = true;
            mLastPost = now;
            ++mPosts;
            summary = snapshotLocked();
        }
        logSummary(summary);
    }

    bool shouldLog(DiagnosticEvent event) {
        std::lock_guard<std::mutex> lock(mMutex);
        return mEventLogs[static_cast<size_t>(event)].take(mNow());
    }

    void colorBufferCreated(uint64_t rgbaBytes) {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            ++mResources.created;
            mResources.liveRgba += rgbaBytes;
            ++mResourceRevision;
            summary = snapshotLocked();
        }
        logSummary(summary);
    }
    void colorBufferReleased(uint64_t rgbaBytes) {
        std::lock_guard<std::mutex> lock(mMutex);
        ++mResources.released;
        mResources.liveRgba -= rgbaBytes;
        ++mResourceRevision;
    }
    void cleanupDeferred(uint64_t rgbaBytes) {
        std::lock_guard<std::mutex> lock(mMutex);
        ++mResources.deferred;
        mResources.pendingRgba += rgbaBytes;
        ++mResourceRevision;
    }
    void cleanupFinished(uint64_t rgbaBytes, bool recovered) {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            if (recovered)
                ++mResources.recovered;
            else
                ++mResources.abandoned;
            mResources.pendingRgba -= rgbaBytes;
            ++mResourceRevision;
            summary = snapshotLocked();
        }
        logSummary(summary);
    }
    void renderThreadCreated() {
        std::lock_guard<std::mutex> lock(mMutex);
        ++mResources.threadsCreated;
        ++mResourceRevision;
    }
    void eglContextCpuOnly() {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            ++mResources.eglContextCpuOnly;
            ++mResourceRevision;
            summary = snapshotLocked();
        }
        logSummary(summary);
    }
    void eglContextRestoreFailed() {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            ++mResources.eglContextRestoreFailures;
            ++mResourceRevision;
            summary = snapshotLocked();
        }
        logSummary(summary);
    }
    void renderThreadReleased() {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            ++mResources.threadsReleased;
            ++mResourceRevision;
            summary = snapshotLocked();
        }
        logSummary(summary);
    }
    void log() {
        std::optional<Snapshot> summary;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            summary = snapshotLocked(true);
        }
        logSummary(summary);
    }

    // Local wall clock time, e.g. 2026-11-29T18:09:17.042.
    static std::array<char, 32> wallClock() {
        const auto now = std::chrono::system_clock::now();
        const time_t t = std::chrono::system_clock::to_time_t(now);
        const int ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch())
                .count() %
            1000);
        struct tm tm = {};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        std::array<char, 32> out{};
        snprintf(out.data(), out.size(), "%04d-%02d-%02dT%02d:%02d:%02d.%03d",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
                 tm.tm_sec, ms);
        return out;
    }

   private:
    static constexpr size_t kSourceCount = static_cast<size_t>(ReadbackSource::Count);
    // Per-minute counts of calls over 5, 20, 50 and 100 ms.
    static constexpr std::array<uint64_t, 4> kOverUs = {5000, 20000, 50000, 100000};
    // Post intervals over 50, 100 and 250 ms.
    static constexpr std::array<uint32_t, 3> kPostOverUs = {50000, 100000, 250000};
    // At 240 posts a second a minute is 14400 intervals; keep a margin.
    static constexpr size_t kMaxPostIntervals = 1 << 16;
    struct LogBudget {
        Clock::time_point window{};
        unsigned reported = 0;
        bool take(Clock::time_point now) {
            if (now - window >= std::chrono::minutes(1)) {
                window = now;
                reported = 0;
            }
            if (reported == 3) return false;
            ++reported;
            return true;
        }
    };
    struct Readbacks {
        uint64_t calls = 0, bytes = 0, elapsedUs = 0, maxUs = 0, failures = 0;
        uint64_t loggedCalls = 0;
        // Since the last line of this source.
        uint64_t minuteCalls = 0, minuteMaxUs = 0;
        std::array<uint64_t, 4> minuteOver{};
        int width = 0, height = 0;
        uint32_t handle = 0;
        uint64_t puid = 0;
        LogBudget failureDetails;
    };
    struct Resources {
        uint64_t created = 0, released = 0, liveRgba = 0;
        uint64_t deferred = 0, recovered = 0, abandoned = 0, pendingRgba = 0;
        uint64_t threadsCreated = 0, threadsReleased = 0;
        uint64_t eglContextCpuOnly = 0;
        uint64_t eglContextRestoreFailures = 0;
    };
    struct PostIntervals {
        uint64_t posts = 0;          // since start
        uint64_t intervals = 0;      // in this window
        uint64_t dropped = 0;        // intervals not kept (window full)
        uint32_t p50Us = 0, p95Us = 0, maxUs = 0;
        std::array<uint64_t, 3> over{};
    };
    struct Snapshot {
        std::array<Readbacks, kSourceCount> rows{};
        std::array<bool, kSourceCount> changed{};
        Resources resources;
        bool resourcesChanged = false;
        std::optional<PostIntervals> post;
    };
    // Sorts |us| in part. Nearest-rank percentiles.
    static PostIntervals summarizePostIntervals(std::vector<uint32_t>& us) {
        PostIntervals p;
        p.intervals = us.size();
        if (us.empty()) return p;
        const auto rank = [&](double q) {
            size_t k = static_cast<size_t>(q * static_cast<double>(us.size()) + 0.999999);
            k = std::min(std::max<size_t>(k, 1), us.size()) - 1;
            std::nth_element(us.begin(), us.begin() + k, us.end());
            return us[k];
        };
        p.p50Us = rank(0.50);
        p.p95Us = rank(0.95);
        p.maxUs = *std::max_element(us.begin(), us.end());
        for (uint32_t v : us) {
            for (size_t i = 0; i < kPostOverUs.size(); ++i) p.over[i] += v > kPostOverUs[i];
        }
        return p;
    }
    static const char* name(ReadbackSource source) {
        switch (source) {
            case ReadbackSource::Guest:
                return "guest";
            case ReadbackSource::GuestDma:
                return "guest-dma";
            case ReadbackSource::HostScreenshot:
                return "host-screenshot";
            case ReadbackSource::HostQuery:
                return "host-size-query";
            case ReadbackSource::HostFrame:
                return "host-frame-submit";
            case ReadbackSource::GlPixels:
                return "gl-pixels";
            case ReadbackSource::GlScaled:
                return "gl-scaled";
            case ReadbackSource::HostFrameMap:
                return "host-frame-map";
            case ReadbackSource::HostFrameCopy:
                return "host-frame-copy";
            case ReadbackSource::Count:
                break;
        }
        return "invalid";
    }
    std::optional<Snapshot> snapshotLocked(bool force = false) {
        const auto now = mNow();
        if (!force && now - mLastLog < std::chrono::minutes(1)) return std::nullopt;
        mLastLog = now;
        Snapshot snapshot;
        for (size_t i = 0; i < mReadbacks.size(); ++i) {
            auto& row = mReadbacks[i];
            if (row.calls == row.loggedCalls) continue;
            snapshot.rows[i] = row;
            snapshot.changed[i] = true;
            row.loggedCalls = row.calls;
            row.minuteCalls = 0;
            row.minuteMaxUs = 0;
            row.minuteOver = {};
        }
        snapshot.resources = mResources;
        snapshot.resourcesChanged = mResourceRevision != mLoggedResourceRevision;
        mLoggedResourceRevision = mResourceRevision;
        if (!mPostIntervalsUs.empty() || mPostIntervalsDropped) {
            PostIntervals post = summarizePostIntervals(mPostIntervalsUs);
            post.posts = mPosts;
            post.dropped = mPostIntervalsDropped;
            snapshot.post = post;
            mPostIntervalsUs.clear();
            mPostIntervalsDropped = 0;
        }
        return snapshot;
    }
    // The per-minute fields and wall= are appended at the end of each line,
    // so readers that look for the older fields by name keep working.
    static void logSummary(const std::optional<Snapshot>& snapshot) {
        if (!snapshot) return;
        const auto wall = wallClock();
        for (size_t i = 0; i < snapshot->rows.size(); ++i) {
            if (!snapshot->changed[i]) continue;
            const auto& row = snapshot->rows[i];
            GFXSTREAM_INFO(
                "MAS: readback source=%s calls=%llu bytes=%llu failures=%llu "
                "totalUs=%llu maxUs=%llu lastSize=%dx%d lastCb=%u lastPuid=%llu "
                "minuteCalls=%llu minuteMaxUs=%llu gt5ms=%llu gt20ms=%llu gt50ms=%llu "
                "gt100ms=%llu wall=%s",
                name(static_cast<ReadbackSource>(i)), static_cast<unsigned long long>(row.calls),
                static_cast<unsigned long long>(row.bytes),
                static_cast<unsigned long long>(row.failures),
                static_cast<unsigned long long>(row.elapsedUs),
                static_cast<unsigned long long>(row.maxUs), row.width, row.height, row.handle,
                static_cast<unsigned long long>(row.puid),
                static_cast<unsigned long long>(row.minuteCalls),
                static_cast<unsigned long long>(row.minuteMaxUs),
                static_cast<unsigned long long>(row.minuteOver[0]),
                static_cast<unsigned long long>(row.minuteOver[1]),
                static_cast<unsigned long long>(row.minuteOver[2]),
                static_cast<unsigned long long>(row.minuteOver[3]), wall.data());
        }
        if (snapshot->post) {
            const auto& post = *snapshot->post;
            GFXSTREAM_INFO(
                "MAS: readback post-interval posts=%llu intervals=%llu p50Us=%u p95Us=%u "
                "maxUs=%u gt50ms=%llu gt100ms=%llu gt250ms=%llu dropped=%llu wall=%s",
                static_cast<unsigned long long>(post.posts),
                static_cast<unsigned long long>(post.intervals), post.p50Us, post.p95Us,
                post.maxUs, static_cast<unsigned long long>(post.over[0]),
                static_cast<unsigned long long>(post.over[1]),
                static_cast<unsigned long long>(post.over[2]),
                static_cast<unsigned long long>(post.dropped), wall.data());
        }
        // MAS local (ModAVD/ModAVD#254): the memory counters, in the same batch.
        MemoryDiagnostics::get().logSummary(wall.data());
        if (!snapshot->resourcesChanged) return;
        const auto& resources = snapshot->resources;
        GFXSTREAM_INFO(
            "MAS: readback resources cbCreated=%llu cbReleased=%llu "
            "cbRgbaEstimateBytes=%llu cleanupDeferred=%llu cleanupRecovered=%llu "
            "cleanupAbandoned=%llu pendingRgbaEstimateBytes=%llu "
            "threadsCreated=%llu threadsReleased=%llu eglContextCpuOnly=%llu "
            "eglContextRestoreFailures=%llu wall=%s",
            static_cast<unsigned long long>(resources.created),
            static_cast<unsigned long long>(resources.released),
            static_cast<unsigned long long>(resources.liveRgba),
            static_cast<unsigned long long>(resources.deferred),
            static_cast<unsigned long long>(resources.recovered),
            static_cast<unsigned long long>(resources.abandoned),
            static_cast<unsigned long long>(resources.pendingRgba),
            static_cast<unsigned long long>(resources.threadsCreated),
            static_cast<unsigned long long>(resources.threadsReleased),
            static_cast<unsigned long long>(resources.eglContextCpuOnly),
            static_cast<unsigned long long>(resources.eglContextRestoreFailures), wall.data());
    }

    std::mutex mMutex;
    Now mNow;
    std::array<LogBudget, static_cast<size_t>(DiagnosticEvent::Count)> mEventLogs{};
    std::array<Readbacks, kSourceCount> mReadbacks{};
    Clock::time_point mLastLog;
    // Post intervals of the current window, in microseconds.
    std::vector<uint32_t> mPostIntervalsUs;
    uint64_t mPostIntervalsDropped = 0;
    uint64_t mPosts = 0;
    bool mHavePost = false;
    Clock::time_point mLastPost{};
    Resources mResources;
    uint64_t mResourceRevision = 0, mLoggedResourceRevision = 0;
};

class ReadbackScope {
   public:
    ReadbackScope(ReadbackSource source, int width, int height, uint64_t bytes,
                  ReadbackOutcome outcome = ReadbackOutcome::Returned)
        : mSource(source), mWidth(width), mHeight(height), mBytes(bytes), mOutcome(outcome) {}
    ReadbackScope(const ReadbackScope&) = delete;
    ReadbackScope& operator=(const ReadbackScope&) = delete;
    ~ReadbackScope() {
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                                 ReadbackDiagnostics::Clock::now() - mStart)
                                 .count();
        ReadbackDiagnostics::get().readback(mSource, mWidth, mHeight, mBytes,
                                            static_cast<uint64_t>(elapsed), mOutcome, mHandle,
                                            mPuid);
    }
    void result(bool ok) { mOutcome = ok ? ReadbackOutcome::Returned : ReadbackOutcome::Failed; }
    void bytes(uint64_t bytes) { mBytes = bytes; }
    void dimensions(int width, int height) {
        mWidth = width;
        mHeight = height;
    }
    void identity(uint32_t handle, uint64_t puid = 0) {
        mHandle = handle;
        mPuid = puid;
    }

   private:
    const ReadbackSource mSource;
    int mWidth, mHeight;
    uint64_t mBytes;
    ReadbackOutcome mOutcome;
    uint32_t mHandle = 0;
    uint64_t mPuid = 0;
    const ReadbackDiagnostics::Clock::time_point mStart = ReadbackDiagnostics::Clock::now();
};

}  // namespace host
}  // namespace gfxstream
