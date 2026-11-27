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

// MAS local experiment: keep the ASG consumer "awake" (report RENDERING while
// it spins on an empty ring) so the guest skips ASG_NOTIFY_AVAILABLE pings.
//
// ANDROID_EMU_ASG_AWAKE_SPIN_US=N (N > 0): spin up to N microseconds on an
//   empty ring before going to sleep. Unset or 0 keeps the stock behavior.
// ANDROID_EMU_ASG_STATS=1: log ping / sleep counters every 5 seconds
//   (prefix "asg-awake:").
// Both are read once per process.

namespace gfxstream {
namespace host {

// Value of ANDROID_EMU_ASG_AWAKE_SPIN_US, 0 if unset or invalid.
uint32_t asgAwakeSpinUs();

// The consumer really blocked in onUnavailableRead().
void asgAwakeNoteSleep();
// The consumer found data in the pre-sleep recheck and did not block.
void asgAwakeNoteRecheckHit();
// One ASG_NOTIFY_AVAILABLE ping was received (counted regardless of the switch).
void asgNoteNotifyAvailable();

// Prints one "asg-awake:" line if ANDROID_EMU_ASG_STATS=1, at least 5 seconds
// passed since the last line and some counter changed. Cheap when disabled.
void asgStatsMaybeLog();

}  // namespace host
}  // namespace gfxstream
