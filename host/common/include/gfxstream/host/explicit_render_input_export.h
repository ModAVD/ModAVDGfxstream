// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "explicit_render_input_contract.h"
#include <functional>
namespace gfxstream::host {
struct ProductionFrameLease {
    using Metadata=modavd::frame_inputs::FrameMetadata;
    using ObjectId=modavd::frame_inputs::ObjectId;
    using Role=modavd::frame_inputs::Role;
    using Format=modavd::frame_inputs::Format;
    using Layout=modavd::frame_inputs::Layout;
    struct Resource {
        ObjectId object{},allocation{};
        uint64_t allocationBytes=0;
        uint32_t width=0,height=0;
        Role role=Role::Count;
        Format format=Format::Rgba8Unorm;
        Layout layout=Layout::ShaderRead;
        // Sender-owned local NT handle, duplicated by authenticated IPC.
        uint64_t localHandle=0;
    };
    struct Timeline {
        ObjectId object{};
        uint64_t value=0,localHandle=0;
    };
    Metadata metadata{};
    std::array<Resource,modavd::frame_inputs::kRoles> resources{};
    Timeline ready{},retired{};
    uint64_t adapter=0,boxedDevice=0,boxedQueue=0,boxedPresentImage=0;
    uint32_t queueFamily=UINT32_MAX;
    std::shared_ptr<const void> keepAlive{};
    // Broker calls only after proving the frame was never transferred to a
    // consumer. Source completion is still required before retiring the lease.
    std::function<void()> cancelUnpublished;
    // Only the authenticated publisher may certify an exact NeverConsumed ACK
    // after receiver handle closure, with no GPU use.
    std::function<void()> retireNeverConsumed;
    std::function<bool()> readyComplete,retiredComplete;
};
}
