// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "owned-qa-wire-adapter.h"
namespace modavd::qa {
bool ownedQaTransportBound() noexcept;
enum class OwnedQaBridgeOutcome { Pass, Rejected, SourceLifetimeUncertain, TransportFailed };
struct OwnedQaBridgeResult {
 OwnedQaBridgeOutcome outcome=OwnedQaBridgeOutcome::Rejected;
 uint64_t outputHash=0,foreground=0,background=0;
};
OwnedQaBridgeResult ownedQaBridgeCommit(std::unique_ptr<OwnedQaVkSender>&, const OwnedQaHostVkContext&,
 const QaWireFrame&,const QaWireTag&,VkFence,const std::array<OwnedQaVkImage,5>&) noexcept;
}
