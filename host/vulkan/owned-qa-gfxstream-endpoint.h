// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "owned-qa-private-transport.h"
namespace modavd::qa {
// Endpoint for explicit, authenticated owned launcher. This API is not
// accessible to guest Vulkan commands. A launcher must provide the exact
// restricted inherited process HANDLE and inherited private pipe endpoints,
// not a PID lookup. Handles are duplicated locally; caller retains originals.
bool ownedQaTransportBound() noexcept;
bool ownedQaSendAndAwait(OwnedQaFrame&& packet,Ack& receipt) noexcept;
}
extern "C" __declspec(dllexport) int gfxstream_owned_qa_bind_transport(
 HANDLE exactReceiverProcess,DWORD expectedReceiverPid,HANDLE pipeFromReceiver,
 HANDLE pipeToReceiver,uint64_t nonceLo,uint64_t nonceHi);
