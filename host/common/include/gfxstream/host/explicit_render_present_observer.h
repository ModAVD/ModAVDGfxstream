// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <functional>
#include <memory>

#include "gfxstream/host/color_buffer_interface.h"

namespace gfxstream::host {
class ProcessResources;
struct ProductionFrameLease;
// In-process observations from the actual decoder/FrameBuffer. These values
// are NOT a guest ABI and must never be serialized as native addresses.
struct ExplicitReleaseObservation {
    uint64_t boxedDevice = 0, boxedQueue = 0, boxedImage = 0;
    IColorBufferRef source;
};
struct ExplicitComposeObservation {
    // Registry-owned connection identity. A guest PUID alone is NOT auth.
    std::shared_ptr<const void> connection;
    IColorBufferRef source, target;
    uint32_t display = 0;
    uint32_t width = 0, height = 0;
};
struct ExplicitPostObservation {
    IColorBufferRef target;
    uint32_t display = 0;
};
// Installed only by the authenticated instance controller, not by a guest
// command, an environment variable, or an ordinary graphics connection.
// Callback implementations must only record bounded state: no renderer calls,
// GPU waits, or IPC blocking while a graphics ownership lock is held.
class ExplicitRenderPresentObserver {
public:
    virtual ~ExplicitRenderPresentObserver() = default;
    // Trusted decoder-side authorization only after real same-context typed
    // objects, explicit renderer opt-in and normal selected host provider.
    virtual bool authorizeExplicitRenderer(std::shared_ptr<const ProcessResources>,uint64_t,uint64_t,
                                           uint32_t) noexcept { return false; }
    virtual bool acceptsRenderer(const ProcessResources*,uint64_t) noexcept { return false; }
    virtual bool registerExplicitRendererInput(const ProcessResources*,uint64_t,uint64_t,uint64_t,
        uint64_t,uint64_t,std::shared_ptr<const ProductionFrameLease>,std::function<void()>) noexcept { return false; }

    virtual void released(const ExplicitReleaseObservation&) noexcept = 0;
    virtual void composed(const ExplicitComposeObservation&) noexcept = 0;
    virtual void posted(const ExplicitPostObservation&) noexcept = 0;
};
}  // namespace gfxstream::host
