// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "explicit_render_input_contract.h"

namespace modavd::frame_inputs {
constexpr uint32_t kSubmitOpcode = 249069715; // SHA256-based Gfxstream opcode allocation
constexpr size_t kSubmitBodyBytes = 96 + kWireBytes;
constexpr size_t kSubmitMaxPacketBytes = 12 + kSubmitBodyBytes;

struct SubmitObjects {
    uint64_t device = 0, queue = 0, presentImage = 0;
    std::array<uint64_t,kRoles> images{};
    uint64_t ready = 0, retired = 0, readyValue = 0, retiredValue = 0;
};
inline bool validSubmitObjects(const SubmitObjects& o) {
    if (!o.device || !o.queue || !o.presentImage || !o.ready || !o.retired ||
        o.ready == o.retired || !o.readyValue || !o.retiredValue) return false;
    for (size_t i=0; i<kRoles; ++i) {
        if (!o.images[i] || o.images[i] == o.presentImage) return false;
        for (size_t j=0; j<i; ++j) if (o.images[i] == o.images[j]) return false;
    }
    return true;
}
// Host decoder calls this only after validating the outer opcode, packet
// length and negotiated stream sequence header. Typed IDs are still untrusted
// here: ownership, layouts, aliasing, allocation pins and actual presentation
// must be proven by the host registries before accepting the lease.
inline bool decodeSubmitBody(const uint8_t* bytes, size_t size,
                             SubmitObjects& objects, FrameMetadata& metadata) {
    if (!bytes || size!=kSubmitBodyBytes) return false;
    size_t at=0;
    auto u64=[&]() {
        uint64_t x=0;
        for(unsigned i=0;i<8;++i) x |= uint64_t(bytes[at++])<<(8*i);
        return x;
    };
    SubmitObjects o;
    o.device=u64(); o.queue=u64(); o.presentImage=u64();
    for(auto& image:o.images) image=u64();
    o.ready=u64(); o.retired=u64(); o.readyValue=u64(); o.retiredValue=u64();
    FrameMetadata m;
    if (!validSubmitObjects(o) || !decodeMetadata(bytes+at,size-at,m) ||
        !validMetadata(m)) return false;
    objects=o; metadata=m;
    return true;
}
struct SubmitPacket {
    std::array<uint8_t,kSubmitMaxPacketBytes> bytes{};
    size_t size = 0;
};
inline SubmitPacket makeSubmitPacket(uint32_t cap, bool sequenceEnabled, uint32_t seq,
                                     const SubmitObjects& o, const uint8_t* metadata,
                                     size_t size) {
    SubmitPacket result;
    FrameMetadata decoded;
    if (cap != kVersion || !validSubmitObjects(o) ||
        !decodeMetadata(metadata,size,decoded) || !validMetadata(decoded)) return result;
    size_t at = 0;
    auto u32 = [&](uint32_t x) {
        for (unsigned i=0;i<4;++i) result.bytes[at++] = uint8_t(x>>(8*i));
    };
    auto u64 = [&](uint64_t x) {
        for (unsigned i=0;i<8;++i) result.bytes[at++] = uint8_t(x>>(8*i));
    };
    const size_t length = (sequenceEnabled ? 12 : 8) + kSubmitBodyBytes;
    u32(kSubmitOpcode); u32(static_cast<uint32_t>(length));
    if (sequenceEnabled) u32(seq);
    u64(o.device); u64(o.queue); u64(o.presentImage);
    for (auto image : o.images) u64(image);
    u64(o.ready); u64(o.retired); u64(o.readyValue); u64(o.retiredValue);
    std::memcpy(result.bytes.data()+at,metadata,size);
    at += size;
    if (at != length) return {};
    result.size = at;
    return result;
}
} // namespace modavd::frame_inputs
