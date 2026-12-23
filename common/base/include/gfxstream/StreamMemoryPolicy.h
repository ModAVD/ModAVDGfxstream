// Copyright 2025 The Android Open Source Project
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
#include <cstdlib>

namespace gfxstream::base {

inline bool streamMemoryOption(const char* name) {
    const char* value = std::getenv(name);
    return value && value[0] == '1' && value[1] == '\0';
}

struct LargeStreamBurst {
    using Clock = std::chrono::steady_clock;
    using Now = Clock::time_point (*)();
    static constexpr auto kHold = std::chrono::seconds(2);
    static constexpr size_t kLarge = 8 * 1024 * 1024;

    void note(Clock::time_point now) {
        if (mSeen && now - mLast < kHold) mUntil = now + kHold;
        mLast = now;
        mSeen = true;
    }

    bool holding(Clock::time_point now) const { return now < mUntil; }

private:
    Clock::time_point mLast{};
    Clock::time_point mUntil = Clock::time_point::min();
    bool mSeen = false;
};

}  // namespace gfxstream::base
