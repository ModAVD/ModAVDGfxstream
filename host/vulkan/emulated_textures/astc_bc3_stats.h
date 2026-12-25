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
#pragma once

// MAS local (ModAVD/ModAVD#254): what the emulated ASTC images are stored as, so that one run
// tells how much transcoding them to BC3 or BC7 saves. Header only, one instance per
// process (the libraries are all linked into the one backend DLL).
//
// At most one line a minute, only after something changed, written from vkQueueSubmit:
//   MAS: astc-bc3 mode=2 bc3Srgb=120/503316480 bc3Unorm=0/0 rgba8Srgb=7/58720256
//       rgba8Unorm=310/1300234240 rgba8Why=unorm:310/1300234240,layers:7/58720256 wall=...
// <images>/<bytes> of live emulated ASTC images by what they are stored as (BC3 or RGBA8) and
// whether their format is SRGB; bytes are the output image's memory requirements (the original
// ASTC blocks, kept next to it either way, are not in it). In mode 3 the first two are called
// bc7Srgb and bc7Unorm: a process never has both BC3 and BC7. rgba8Why: the RGBA8 ones by the
// reason they were not transcoded (AstcBc3Reason; "-" when there are none).
//
// The first image of each (format, image type, reason) also gets a line of its own, written by
// CompressedImageInfo::countInAstcBc3Stats():
//   MAS: emulated texture VK_FORMAT_ASTC_6x6_SRGB_BLOCK VK_IMAGE_TYPE_2D
//       -> VK_FORMAT_BC3_SRGB_BLOCK (SRGB colour texture, ...; ANDROID_EMU_VK_ASTC_BC3=2 ...)
//       first image 1024x1024x1 ...

#include <time.h>
#include <vulkan/vulkan.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include "emulated_textures/astc_bc3_policy.h"
#include "gfxstream/common/logging.h"
#include "gfxstream/system/System.h"
#include "vulkan/vk_enum_string_helper.h"

namespace gfxstream {
namespace host {
namespace vk {

inline bool astcBc3StatsEnabled() {
#if defined(_WIN32)
    static const bool enabled =
        gfxstream::base::getEnvironmentVariable("ANDROID_EMU_VK_ASTC_BC3_STATS") == "1";
    return enabled;
#else
    return false;
#endif
}

class AstcBc3Stats {
   public:
    using Clock = std::chrono::steady_clock;
    using Now = Clock::time_point (*)();

    explicit AstcBc3Stats(Now now = Clock::now) : mNow(now) {}

    static AstcBc3Stats& get() {
        static AstcBc3Stats stats;
        return stats;
    }

    void imageCreated(bool transcoded, VkFormat format, AstcBc3Reason reason, uint64_t bytes) {
        std::lock_guard<std::mutex> lock(mMutex);
        auto& c = cell(transcoded, isAstcLdrSrgb(format));
        ++c.images;
        c.bytes += bytes;
        auto& byFormat = mByFormat[format][transcoded ? 1 : 0];
        ++byFormat.images;
        byFormat.bytes += bytes;
        if (!transcoded) {
            auto& r = mRgba8ByReason[reasonIndex(reason)];
            ++r.images;
            r.bytes += bytes;
        }
        mDirty.store(true, std::memory_order_relaxed);
    }
    void imageDestroyed(bool transcoded, VkFormat format, AstcBc3Reason reason, uint64_t bytes) {
        std::lock_guard<std::mutex> lock(mMutex);
        auto& c = cell(transcoded, isAstcLdrSrgb(format));
        --c.images;
        c.bytes -= bytes;
        auto it = mByFormat.find(format);
        auto& byFormat = it->second[transcoded ? 1 : 0];
        --byFormat.images;
        byFormat.bytes -= bytes;
        if (!it->second[0].images && !it->second[1].images) mByFormat.erase(it);
        if (!transcoded) {
            auto& r = mRgba8ByReason[reasonIndex(reason)];
            --r.images;
            r.bytes -= bytes;
        }
        mDirty.store(true, std::memory_order_relaxed);
    }

    // True the first time a (format, type, reason) is seen: the caller logs it.
    bool firstSeen(VkFormat format, VkImageType type, AstcBc3Reason reason) {
        std::lock_guard<std::mutex> lock(mMutex);
        return mSeen.insert({format, type, reason}).second;
    }

    // Writes the line if something changed and the last one is a minute old (or there was
    // none). Cheap when nothing changed: one relaxed load.
    void maybeLog(AstcBc3Mode mode) {
        const std::string line = takeLine(mode);
        if (!line.empty()) GFXSTREAM_WARNING("%s", line.c_str());
    }

    // The line maybeLog() would write now, or an empty string; counts as written.
    std::string takeLine(AstcBc3Mode mode) {
        if (!mDirty.load(std::memory_order_relaxed)) return {};
        std::lock_guard<std::mutex> lock(mMutex);
        const auto now = mNow();
        if (mLogged && now - mLastLog < std::chrono::minutes(1)) return {};
        mLogged = true;
        mLastLog = now;
        mDirty.store(false, std::memory_order_relaxed);
        return summaryLineLocked(mode, wallClock().data());
    }

    std::string summaryLine(AstcBc3Mode mode, const char* wall) {
        std::lock_guard<std::mutex> lock(mMutex);
        return summaryLineLocked(mode, wall);
    }

    static const char* shortName(AstcBc3Reason reason) {
        switch (reason) {
            case AstcBc3Reason::NotAstc:
                return "notAstc";
            case AstcBc3Reason::ModeOff:
                return "off";
            case AstcBc3Reason::Transcoded:
                return "bc3";
            case AstcBc3Reason::TranscodedUnorm:
                return "bc7Unorm";
            case AstcBc3Reason::UnormFormat:
                return "unorm";
            case AstcBc3Reason::UnormSmallBlock:
                return "unormSmallBlock";
            case AstcBc3Reason::NotImage2D:
                return "not2d";
            case AstcBc3Reason::MultiLayer:
                return "layers";
            case AstcBc3Reason::Flags:
                return "flags";
            case AstcBc3Reason::CreateChain:
                return "createChain";
            case AstcBc3Reason::Usage:
                return "usage";
            case AstcBc3Reason::Tiling:
                return "tiling";
            case AstcBc3Reason::Samples:
                return "samples";
            case AstcBc3Reason::NoDispatchBase:
                return "noDispatchBase";
            case AstcBc3Reason::TooLarge:
                return "tooLarge";
            case AstcBc3Reason::HostImageLimits:
                return "hostImageLimits";
        }
        return "unknown";
    }

    // Local wall clock time, e.g. 2026-11-29T18:09:17.042 (same as the readback lines).
    static std::array<char, 32> wallClock() {
        const auto now = std::chrono::system_clock::now();
        const time_t t = std::chrono::system_clock::to_time_t(now);
        const int ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() %
            1000);
        struct tm tm = {};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        std::array<char, 32> out{};
        snprintf(out.data(), out.size(), "%04d-%02d-%02dT%02d:%02d:%02d.%03d", tm.tm_year + 1900,
                 tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
        return out;
    }

   private:
    static constexpr size_t kReasons = static_cast<size_t>(AstcBc3Reason::HostImageLimits) + 1;
    struct Cell {
        int64_t images = 0;
        int64_t bytes = 0;
    };
    static size_t reasonIndex(AstcBc3Reason reason) {
        const size_t i = static_cast<size_t>(reason);
        return i < kReasons ? i : 0;
    }
    Cell& cell(bool transcoded, bool srgb) { return mCells[(transcoded ? 2 : 0) + (srgb ? 1 : 0)]; }

    std::string summaryLineLocked(AstcBc3Mode mode, const char* wall) {
        std::string why;
        for (size_t i = 0; i < kReasons; ++i) {
            const Cell& r = mRgba8ByReason[i];
            if (!r.images && !r.bytes) continue;
            char item[64];
            snprintf(item, sizeof(item), "%s%s:%lld/%lld", why.empty() ? "" : ",",
                     shortName(static_cast<AstcBc3Reason>(i)), static_cast<long long>(r.images),
                     static_cast<long long>(r.bytes));
            why += item;
        }
        const Cell& bs = cell(true, true);
        const Cell& bu = cell(true, false);
        const Cell& rs = cell(false, true);
        const Cell& ru = cell(false, false);
        const bool bc7 = mode == AstcBc3Mode::Bc7;
        const char* key = bc7 ? "bc7" : "bc3";
        char line[1024];
        snprintf(line, sizeof(line),
                 "MAS: astc-bc3 mode=%d %sSrgb=%lld/%lld %sUnorm=%lld/%lld "
                 "rgba8Srgb=%lld/%lld rgba8Unorm=%lld/%lld rgba8Why=%s wall=%s",
                 static_cast<int>(mode), key, static_cast<long long>(bs.images),
                 static_cast<long long>(bs.bytes), key, static_cast<long long>(bu.images),
                 static_cast<long long>(bu.bytes), static_cast<long long>(rs.images),
                 static_cast<long long>(rs.bytes), static_cast<long long>(ru.images),
                 static_cast<long long>(ru.bytes), why.empty() ? "-" : why.c_str(), wall);
        std::string full(line);
        // Diagnostics are opt-in. The map is bounded by the ASTC LDR format set.
        for (const auto& [format, bins] : mByFormat) {
            full += " ";
            full += string_VkFormat(format);
            full += "=" + std::to_string(bins[1].images) + "/" + std::to_string(bins[1].bytes) +
                    (bc7 ? "(BC7)," : "(BC3),") + std::to_string(bins[0].images) + "/" +
                    std::to_string(bins[0].bytes) + "(RGBA8)";
        }
        return full;
    }

    Now mNow;
    std::mutex mMutex;
    std::atomic<bool> mDirty{false};
    bool mLogged = false;
    Clock::time_point mLastLog{};
    std::array<Cell, 4> mCells{};
    std::map<VkFormat, std::array<Cell, 2>> mByFormat;
    std::array<Cell, kReasons> mRgba8ByReason{};
    std::set<std::tuple<VkFormat, VkImageType, AstcBc3Reason>> mSeen;
};

// What one image added to AstcBc3Stats; takes it out again when destroyed. Move-only.
class AstcBc3StatsEntry {
   public:
    AstcBc3StatsEntry() = default;
    AstcBc3StatsEntry(AstcBc3Stats* stats, bool transcoded, VkFormat format, AstcBc3Reason reason,
                      uint64_t bytes)
        : mStats(stats), mTranscoded(transcoded), mFormat(format), mReason(reason), mBytes(bytes) {
        mStats->imageCreated(mTranscoded, mFormat, mReason, mBytes);
    }
    AstcBc3StatsEntry(const AstcBc3StatsEntry&) = delete;
    AstcBc3StatsEntry& operator=(const AstcBc3StatsEntry&) = delete;
    AstcBc3StatsEntry(AstcBc3StatsEntry&& other) noexcept { *this = std::move(other); }
    AstcBc3StatsEntry& operator=(AstcBc3StatsEntry&& other) noexcept {
        if (this != &other) {
            release();
            mStats = other.mStats;
            mTranscoded = other.mTranscoded;
            mFormat = other.mFormat;
            mReason = other.mReason;
            mBytes = other.mBytes;
            other.mStats = nullptr;
        }
        return *this;
    }
    ~AstcBc3StatsEntry() { release(); }

    bool counted() const { return mStats != nullptr; }
    void release() {
        if (mStats) mStats->imageDestroyed(mTranscoded, mFormat, mReason, mBytes);
        mStats = nullptr;
    }

   private:
    AstcBc3Stats* mStats = nullptr;
    bool mTranscoded = false;
    VkFormat mFormat = VK_FORMAT_UNDEFINED;
    AstcBc3Reason mReason = AstcBc3Reason::NotAstc;
    uint64_t mBytes = 0;
};

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
