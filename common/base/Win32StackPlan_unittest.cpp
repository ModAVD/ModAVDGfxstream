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

#include "gfxstream/threads/Win32StackPlan.h"

#include <gtest/gtest.h>
#include <cstdint>

namespace gfxstream::base {
namespace {
constexpr SIZE_T KiB = 1024;
constexpr SIZE_T MiB = KiB * KiB;

TEST(ModavdWin32Stack, PreservesDefaultAndLegacyCommit) {
    EXPECT_EQ(planWin32ThreadStack(0, false).size, SIZE_T{0});
    EXPECT_EQ(planWin32ThreadStack(0, false).flags, DWORD{0});
    EXPECT_EQ(planWin32ThreadStack(2 * MiB, true).size, 2 * MiB);
    EXPECT_EQ(planWin32ThreadStack(2 * MiB, true).flags, DWORD{0});
}

TEST(ModavdWin32Stack, ReservesAtLeastPriorCapacityIncludingTheGuard) {
    EXPECT_EQ(planWin32ThreadStack(512 * KiB, false).size, MiB + 64 * KiB);
    EXPECT_EQ(planWin32ThreadStack(2 * MiB, false).size, 2 * MiB + 64 * KiB);
    EXPECT_EQ(planWin32ThreadStack(2 * MiB, false).flags,
              static_cast<DWORD>(STACK_SIZE_PARAM_IS_A_RESERVATION));
}

struct StackProbe {
    SIZE_T reserve = 0;
    SIZE_T commit = 0;
    bool guard = false;
};

DWORD WINAPI probeCurrentStack(void* opaque) {
    auto& result = *static_cast<StackProbe*>(opaque);
    MEMORY_BASIC_INFORMATION stack{};
    if (!VirtualQuery(&stack, &stack, sizeof(stack))) return 1;
    auto ptr = reinterpret_cast<uintptr_t>(stack.AllocationBase);
    while (true) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<const void*>(ptr), &region, sizeof(region)) ||
            region.AllocationBase != stack.AllocationBase || !region.RegionSize) break;
        result.reserve += region.RegionSize;
        if (region.State == MEM_COMMIT) result.commit += region.RegionSize;
        if (region.Protect & PAGE_GUARD) result.guard = true;
        ptr += region.RegionSize;
    }
    return 0;
}

TEST(ModavdWin32Stack, NativeReserveUsesGuardAndDoesNotCommitTheWholeRequest) {
    StackProbe probe;
    const auto plan = planWin32ThreadStack(2 * MiB, false);
    HANDLE thread = CreateThread(nullptr, plan.size, &probeCurrentStack, &probe, plan.flags, nullptr);
    ASSERT_NE(thread, nullptr);
    const auto wait = WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    ASSERT_EQ(wait, DWORD{WAIT_OBJECT_0});
    EXPECT_GE(probe.reserve, 2 * MiB + 64 * KiB);
    EXPECT_LT(probe.commit, 2 * MiB);
    EXPECT_TRUE(probe.guard);
}
}  // namespace
}  // namespace gfxstream::base
