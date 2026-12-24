// SPDX-License-Identifier: Apache-2.0
#include "owned-qa-gfxstream-adapter.h"
#include "owned-qa-gfxstream-endpoint.h"
#include <cstdio>
namespace modavd::qa {
OwnedQaBridgeResult ownedQaBridgeCommit(std::unique_ptr<OwnedQaVkSender>& sender,const OwnedQaHostVkContext& context,
 const QaWireFrame& wire,const QaWireTag& commit,VkFence source,const std::array<OwnedQaVkImage,5>& images) noexcept {
 bool possiblyReadingSource=false;
 try {
  if(!ownedQaTransportBound())return {};
  if(!sender){auto candidate=std::make_unique<OwnedQaVkSender>();candidate->open(context);sender=std::move(candidate);}
  auto frame=makeOwnedQaVkFrame(wire,commit,context,sender->adapterLuid(),source,images);
  if(!frame)return {};
  possiblyReadingSource=true;
  if(!sender->submit(*frame)){possiblyReadingSource=false;return {};}
  if(!sender->waitReady(commit.frameId,5000))return {OwnedQaBridgeOutcome::SourceLifetimeUncertain};
  possiblyReadingSource=false;
  auto packet=sender->poll(commit.frameId);
  Ack receipt{};
  if(!packet||!ownedQaSendAndAwait(std::move(*packet),receipt)||!sender->retired(commit.frameId))
    return {OwnedQaBridgeOutcome::TransportFailed};
  return {OwnedQaBridgeOutcome::Pass,receipt[6],receipt[7],receipt[8]};
 }catch(const std::exception& e){
  fprintf(stderr,"OWNED_QA_BRIDGE exception: %s\n",e.what());
  return {possiblyReadingSource?OwnedQaBridgeOutcome::SourceLifetimeUncertain:OwnedQaBridgeOutcome::Rejected};
 }catch(...){return {possiblyReadingSource?OwnedQaBridgeOutcome::SourceLifetimeUncertain:OwnedQaBridgeOutcome::Rejected};}
}
}
