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

#include <windows.h>

namespace gfxstream::base {

struct Win32StackPlan {
    SIZE_T size;
    DWORD flags;
};

constexpr Win32StackPlan planWin32ThreadStack(int requested, bool commitFullStack) {
    if (requested <= 0 || commitFullStack) return {static_cast<SIZE_T>(requested), 0};
    // The distributed Next QEMU executable reserves 1 MiB by default. Keep the
    // old whole-MiB reservation plus space for the guard and overflow handling.
    constexpr SIZE_T MiB = 1024 * 1024;
    constexpr SIZE_T GuardMargin = 64 * 1024;
    const auto rounded = (static_cast<SIZE_T>(requested) + MiB - 1) / MiB * MiB;
    return {rounded + GuardMargin, STACK_SIZE_PARAM_IS_A_RESERVATION};
}

}  // namespace gfxstream::base
