// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "owned-qa-vk-sender.h"
#include "qa_frame_wire.h" // supplied by actual Gfxstream owned-fixture decoder
namespace modavd::qa {
// Caller must be the explicitly gated owned-fixture commit handler, holding
// the real native graphics queue lock and validated host ImageInfo records.
// Do not derive layouts/usage/device from untrusted payload or arbitrary images.
inline std::optional<OwnedQaVkFrame> makeOwnedQaVkFrame(
 const QaWireFrame& wire,const QaWireTag& commit,const OwnedQaHostVkContext& ctx,
 LUID adapter,VkFence completedSourceFence,const std::array<OwnedQaVkImage,5>& verifiedHostImages){
 if(!validateWire(wire.tag)||!validateWire(commit)||commit.role!=kRoleCommit||!sameFrame(wire.tag,commit)||
    commit.frameId!=wire.lastCompleted+1||commit.queueFamily!=ctx.family||!ctx.device||!ctx.queue||!completedSourceFence)return {};
 OwnedQaVkFrame f{};auto& m=f.info;m.frameId=commit.frameId;m.previousId=commit.previousId;m.slot=commit.slot;
 m.width=commit.width;m.height=commit.height;m.flags=commit.flags;m.jitterX=commit.jitterX;m.jitterY=commit.jitterY;
 m.deltaMs=commit.deltaMs;m.mvScaleX=commit.mvScaleX;m.mvScaleY=commit.mvScaleY;m.exposure=commit.exposure;
 m.knownRectX=commit.knownRectX;m.knownDeltaX=commit.knownDeltaX;m.readyValue=m.retiredValue=commit.frameId;m.adapter=adapter;
 f.device=ctx.device;f.queue=ctx.queue;f.sourceComplete=completedSourceFence;
 for(unsigned j=0;j<5;j++){
  if(!wire.images[j]||verifiedHostImages[j].image!=wire.images[j]||verifiedHostImages[j].role!=OwnedQaRole(j))return {};
  f.images[j]=verifiedHostImages[j];
 }
 return validateOwnedQaSenderFrameInfo(m)?std::optional<OwnedQaVkFrame>(f):std::nullopt;
}
}
