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

#include <stdint.h>
#include <stdlib.h>

// MAS local: keep the ASG consumer "awake" (report RENDERING while it spins
// on an empty ring) so the guest skips ASG_NOTIFY_AVAILABLE pings.
//
// ANDROID_EMU_ASG_AWAKE_SPIN_US=N: spin up to N microseconds on an empty ring
//   before going to sleep. Not set: kAsgAwakeSpinUsDefault (on). 0 keeps the
//   stock behavior (off). A stream that mostly sleeps anyway spins less, see
//   AsgSpinBudget.
// ANDROID_EMU_ASG_STATS=1: log the spin setting and ping / sleep counters at WARNING
//   (prefix "asg-awake:"), including when spin is 0. Reports use 5-second windows.
// Both are read once per process.

namespace gfxstream {
namespace host {

// Spin used when ANDROID_EMU_ASG_AWAKE_SPIN_US is not set.
constexpr uint32_t kAsgAwakeSpinUsDefault = 200;
// Larger values are clamped to this (1 s).
constexpr uint32_t kAsgAwakeSpinUsMax = 1000000;

// Turns a value of ANDROID_EMU_ASG_AWAKE_SPIN_US into the spin in
// microseconds. nullptr or "" (not set) gives the default, "0" turns the
// spin off, larger values are clamped to kAsgAwakeSpinUsMax. A value that
// does not start with a digit gives the default and *invalid = true.
inline uint32_t parseAsgAwakeSpinUs(const char* value, bool* invalid = nullptr) {
    if (invalid) {
        *invalid = false;
    }
    if (value == nullptr || value[0] == '\0') {
        return kAsgAwakeSpinUsDefault;
    }
    if (value[0] < '0' || value[0] > '9') {
        if (invalid) {
            *invalid = true;
        }
        return kAsgAwakeSpinUsDefault;
    }
    const unsigned long long parsed = strtoull(value, nullptr, 10);
    if (parsed > kAsgAwakeSpinUsMax) {
        return kAsgAwakeSpinUsMax;
    }
    return static_cast<uint32_t>(parsed);
}

// The spin in microseconds from ANDROID_EMU_ASG_AWAKE_SPIN_US
// (parseAsgAwakeSpinUs()); 0 means off. Read once per process, and the value
// is logged once ("asg-awake: spin_us=...").
uint32_t asgAwakeSpinUs();

// Publish the sleeping state before testing for a final arrival. The guest
// writes the ring's cursor with a seq_cst RMW before checking the host state.
// There is no ordering in which both sides can miss the other's publication.
template <class HasPendingData>
bool asgMayBlockAfterPublishing(uint32_t* state, uint32_t needNotify,
                                HasPendingData hasPendingData) {
    __atomic_store_n(state, needNotify, __ATOMIC_SEQ_CST);
    return !hasPendingData();
}

// How long one stream spins on an empty ring. A spin that ends in a sleep anyway is
// pure loss, so a stream whose gaps mostly outlast the full spin only spins for a
// moment. Used by the reading thread alone.
class AsgSpinBudget {
  public:
    // Long enough for the pauses inside a burst of commands.
    static constexpr uint32_t kShortUs = 50;
    // How much longer than it was a gap may look because the thread had to wake up.
    static constexpr uint32_t kWakeUs = 100;

    explicit AsgSpinBudget(uint32_t fullUs) : mFullUs(fullUs) {}

    uint32_t limitUs() const {
        return mFullUs <= kShortUs || __builtin_popcount(mCovered) >= kGaps / 2 ? mFullUs
                                                                               : kShortUs;
    }

    // A gap ended after |us|; |slept| if the thread went to sleep in it.
    void noteGap(uint64_t us, bool slept) {
        if (!slept && us <= kShortUs) return;  // Both spins cover it.
        // The full spin was too short if the thread slept after it. After the short one only
        // the length of the gap can tell. The same goes for a gap without a sleep: on a busy
        // host the thread can lose the CPU while it spins and find the data much later.
        const bool covered = slept ? limitUs() < mFullUs && us <= uint64_t{mFullUs} + kWakeUs
                                   : us <= mFullUs;
        mCovered = static_cast<uint16_t>(mCovered << 1 | (covered ? 1 : 0));
    }

  private:
    static constexpr int kGaps = 16;

    const uint32_t mFullUs;
    // Whether the full spin covers each of the last kGaps gaps. Starts with the full spin.
    uint16_t mCovered = 0xffff;
};

// The consumer is entering onUnavailableRead(), perhaps after less than the full spin.
void asgAwakeNoteSleep(bool spinCutShort);
// The consumer found data in the pre-sleep recheck and did not block.
void asgAwakeNoteRecheckHit();
// One ASG_NOTIFY_AVAILABLE ping was received (when diagnostics are enabled).
void asgNoteNotifyAvailable();

// Prints one "asg-awake:" line if ANDROID_EMU_ASG_STATS=1, at least 5 seconds
// passed since the last line and some counter changed. Cheap when disabled.
void asgStatsMaybeLog();

}  // namespace host
}  // namespace gfxstream
