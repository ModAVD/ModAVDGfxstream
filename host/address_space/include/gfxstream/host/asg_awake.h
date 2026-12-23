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
//   stock behavior (off).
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

// The consumer is entering onUnavailableRead().
void asgAwakeNoteSleep();
// The consumer found data in the pre-sleep recheck and did not block.
void asgAwakeNoteRecheckHit();
// One ASG_NOTIFY_AVAILABLE ping was received (when diagnostics are enabled).
void asgNoteNotifyAvailable();

// Prints one "asg-awake:" line if ANDROID_EMU_ASG_STATS=1, at least 5 seconds
// passed since the last line and some counter changed. Cheap when disabled.
void asgStatsMaybeLog();

}  // namespace host
}  // namespace gfxstream
