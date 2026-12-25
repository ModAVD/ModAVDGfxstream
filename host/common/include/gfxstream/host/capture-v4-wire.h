// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace modavd::capture_v4 {

struct Id {
    uint64_t id = 0, generation = 0;
    constexpr bool valid() const noexcept { return id != 0 && generation != 0; }
    constexpr bool operator==(const Id& p) const noexcept { return id == p.id && generation == p.generation; }
};

struct Token {
    uint64_t session = 0, capture = 0;
    constexpr bool valid() const noexcept { return session != 0 && capture != 0; }
    constexpr bool operator==(const Token& p) const noexcept { return session == p.session && capture == p.capture; }
};

struct Fence {
    Id object{};
    uint64_t value = 0, receiverHandle = 0;
};

constexpr bool validHandle(uint64_t h) noexcept {
    return h != 0 && h < uint64_t((std::numeric_limits<uintptr_t>::max)());
}

namespace wire_detail {
template <size_t N>
struct Writer {
    std::array<uint8_t, N> bytes{};
    size_t offset = 0;
    constexpr void u32(uint32_t x) noexcept {
        for (unsigned i = 0; i < 4; ++i) bytes[offset++] = uint8_t(x >> (8 * i));
    }
    constexpr void u64(uint64_t x) noexcept {
        for (unsigned i = 0; i < 8; ++i) bytes[offset++] = uint8_t(x >> (8 * i));
    }
    constexpr void id(const Id& x) noexcept {
        u64(x.id);
        u64(x.generation);
    }
    constexpr void token(const Token& x) noexcept {
        u64(x.session);
        u64(x.capture);
    }
    constexpr void fence(const Fence& f) noexcept {
        id(f.object);
        u64(f.value);
        u64(f.receiverHandle);
    }
};

struct Reader {
    const uint8_t* bytes;
    size_t offset = 0;
    constexpr uint32_t u32() noexcept {
        uint32_t x = 0;
        for (unsigned i = 0; i < 4; ++i) x |= uint32_t(bytes[offset++]) << (8 * i);
        return x;
    }
    constexpr uint64_t u64() noexcept {
        uint64_t x = 0;
        for (unsigned i = 0; i < 8; ++i) x |= uint64_t(bytes[offset++]) << (8 * i);
        return x;
    }
    constexpr Id id() noexcept {
        const auto a = u64();
        const auto b = u64();
        return {a, b};
    }
    constexpr Token token() noexcept {
        const auto a = u64();
        const auto b = u64();
        return {a, b};
    }
    constexpr Fence fence() noexcept {
        const auto obj = id();
        const auto val = u64();
        const auto h = u64();
        return {obj, val, h};
    }
};
}  // namespace wire_detail

// Independent, authenticated native double-copy protocol (Color + Real Depth),
// paired with Windows host GPU optical flow for universal 3D frame generation.
constexpr uint32_t kVersion = 4;
constexpr uint32_t kHelloMagic = 0x3448434d;
constexpr uint32_t kBundleMagic = 0x3444434d;
constexpr uint32_t kAckMagic = 0x3441434d;
constexpr uint32_t kHostFlowDoubleCopy = 2;
constexpr uint32_t kCapabilities = kHostFlowDoubleCopy;
constexpr size_t kMaxPendingBundles = 3;
constexpr size_t kHelloBytes = 48;
constexpr size_t kRequestBytes = 48;
constexpr size_t kControlBytes = 64;
constexpr size_t kResourceBytes = 72;
constexpr size_t kBundleBytes = 376;
constexpr size_t kAckBytes = 64;

enum class Kind : uint32_t {
    Engine = 1,
    Request = 2,
    Challenge = 3,
    Proof = 4,
    Ready = 5,
    ReadyAck = 6
};

struct Hello {
    Kind kind = Kind::Engine;
    uint32_t enginePid = 0, receiverPid = 0, capabilities = kCapabilities;
    uint64_t receiverProcessHandle = 0, session = 0;
};

constexpr bool valid(const Hello& h) noexcept {
    return h.kind == Kind::Engine && h.enginePid != 0 && h.receiverPid == 0 &&
           h.receiverProcessHandle == 0 && h.session != 0 && h.capabilities == kCapabilities;
}

struct Peer {
    uint32_t enginePid = 0, receiverPid = 0;
    uint64_t session = 0;
    constexpr bool valid() const noexcept {
        return enginePid != 0 && receiverPid != 0 && enginePid != receiverPid && session != 0;
    }
    constexpr bool operator==(const Peer& p) const noexcept {
        return enginePid == p.enginePid && receiverPid == p.receiverPid && session == p.session;
    }
};

struct Request {
    Peer peer{};
};

struct Control {
    Kind kind = Kind::Challenge;
    Peer peer{};
    uint64_t nonce = 0, receiverProcessHandle = 0;
};

enum class Role : uint32_t { Color = 1, Depth = 2 };
enum class Format : uint32_t { RGBA8Unorm = 1, R32Float = 2 };
enum class DepthConvention : uint32_t { Unknown = 0, Standard = 1, Reversed = 2 };

// ActualAnbPost requires a real release/compose/post chain for the particular
// content generation. DepthKnown requires a verified 3D depth pass from the host
// renderer (never synthesized from 2D UI or constant fallback values).
constexpr uint32_t ActualRenderExecution = 1;
constexpr uint32_t ActualAnbPost = 2;
constexpr uint32_t DepthKnown = 4;
constexpr uint32_t SceneCutSuggested = 8;
constexpr uint32_t DepthClearObserved = 16;
constexpr uint32_t kRequiredBundleFlags = ActualRenderExecution | ActualAnbPost | DepthKnown;
constexpr uint32_t kAllFlags =
    ActualRenderExecution | ActualAnbPost | DepthKnown | SceneCutSuggested | DepthClearObserved;

struct Provenance {
    uint64_t deviceGeneration = 0, queueGeneration = 0, submitSerial = 0,
             commandBufferGeneration = 0, recordingGeneration = 0,
             colorImageGeneration = 0, colorContentGeneration = 0,
             depthImageGeneration = 0, anbImageGeneration = 0,
             anbContentGeneration = 0, postSerial = 0;
};

struct Conventions {
    DepthConvention depth = DepthConvention::Unknown;
    uint32_t reserved = 0;
};

struct Resource {
    Role role{};
    Format format{};
    Id object{}, allocation{};
    uint64_t allocationBytes = 0, payloadBytes = 0, receiverHandle = 0;
};

struct Bundle {
    Token token{};
    uint64_t adapter = 0;
    uint32_t width = 0, height = 0;
    uint32_t sourceDepthWidth = 0, sourceDepthHeight = 0;
    uint32_t depthWriteDraws = 0, slotIndex = 0;
    uint32_t flags = 0;
    Provenance provenance{};
    Conventions conventions{};
    std::array<Resource, 2> resources{};
    Fence ready{}, retired{};
};

enum class Disposition : uint32_t { AllGpuCopied = 1, NoneConsumed = 2 };

struct Ack {
    Token token{};
    Id retiredObject{};
    uint64_t retiredValue = 0;
    Disposition disposition = Disposition::NoneConsumed;
};

constexpr bool valid(const Request& r) noexcept { return r.peer.valid(); }

constexpr bool valid(const Control& c) noexcept {
    if (!c.peer.valid() || c.nonce == 0 || c.nonce == c.peer.session) return false;
    switch (c.kind) {
        case Kind::Proof:
            return validHandle(c.receiverProcessHandle);
        case Kind::Challenge:
        case Kind::Ready:
        case Kind::ReadyAck:
            return c.receiverProcessHandle == 0;
        default:
            return false;
    }
}

constexpr bool fenceValid(const Fence& f) noexcept {
    return f.object.valid() && f.value != 0 && f.value != UINT64_MAX && validHandle(f.receiverHandle);
}

constexpr bool validProvenance(const Provenance& p) noexcept {
    if (p.colorImageGeneration != 0 && p.colorImageGeneration == p.depthImageGeneration) {
        return false;
    }
    return true;
}

constexpr bool validConventions(uint32_t f, const Conventions& c) noexcept {
    if ((f & ~kAllFlags) != 0 || c.reserved != 0 || uint32_t(c.depth) > uint32_t(DepthConvention::Reversed)) {
        return false;
    }
    if (bool(f & DepthKnown) != (c.depth != DepthConvention::Unknown)) return false;
    return true;
}

constexpr bool valid(const Bundle& b) noexcept {
    if (!b.token.valid() || b.adapter == 0 || b.width == 0 || b.height == 0 ||
        b.width > 4096 || b.height > 4096 || b.sourceDepthWidth == 0 || b.sourceDepthHeight == 0 ||
        b.sourceDepthWidth > 8192 || b.sourceDepthHeight > 8192 || b.depthWriteDraws == 0 ||
        b.slotIndex >= kMaxPendingBundles ||
        (b.flags & kRequiredBundleFlags) != kRequiredBundleFlags ||
        !validProvenance(b.provenance) || !validConventions(b.flags, b.conventions)) {
        return false;
    }
    const uint64_t pixels = uint64_t(b.width) * b.height;
    if (pixels > uint64_t(3840) * 2160 || !fenceValid(b.ready) || !fenceValid(b.retired)) return false;
    uint64_t remaining = 128ull * 1024 * 1024;
    std::array<uint64_t, 6> ids{};
    std::array<uint64_t, 4> handles{};
    for (size_t i = 0; i < b.resources.size(); ++i) {
        const auto& x = b.resources[i];
        if (x.role != Role(i + 1) || x.format != Format(i + 1) || !x.object.valid() ||
            !x.allocation.valid() || x.payloadBytes != pixels * 4 ||
            x.allocationBytes < x.payloadBytes || x.allocationBytes > remaining ||
            !validHandle(x.receiverHandle)) {
            return false;
        }
        remaining -= x.allocationBytes;
        ids[2 * i] = x.object.id;
        ids[2 * i + 1] = x.allocation.id;
        handles[i] = x.receiverHandle;
    }
    ids[4] = b.ready.object.id;
    ids[5] = b.retired.object.id;
    handles[2] = b.ready.receiverHandle;
    handles[3] = b.retired.receiverHandle;
    for (size_t i = 0; i < ids.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (ids[i] == ids[j]) return false;
    for (size_t i = 0; i < handles.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (handles[i] == handles[j]) return false;
    return true;
}

constexpr bool sdkInputVerified(const Bundle& b) noexcept {
    return valid(b) && b.conventions.depth != DepthConvention::Unknown;
}

constexpr bool valid(const Ack& a) noexcept {
    return a.token.valid() && a.retiredObject.valid() && a.retiredValue != 0 &&
           a.retiredValue != UINT64_MAX &&
           (a.disposition == Disposition::AllGpuCopied || a.disposition == Disposition::NoneConsumed);
}

constexpr bool matches(const Bundle& b, const Ack& a) noexcept {
    return valid(b) && valid(a) && a.token == b.token && a.retiredObject == b.retired.object &&
           a.retiredValue == b.retired.value;
}

namespace detail {
template <size_t N>
using Writer = wire_detail::Writer<N>;
using Reader = wire_detail::Reader;

template <size_t N>
constexpr void prefix(Writer<N>& w, uint32_t magic, uint32_t tag) noexcept {
    w.u32(magic);
    w.u32(kVersion);
    w.u32(uint32_t(N));
    w.u32(tag);
}

constexpr bool prefix(Reader& r, uint32_t magic, size_t n) noexcept {
    return r.u32() == magic && r.u32() == kVersion && r.u32() == n;
}

template <size_t N>
constexpr void peer(Writer<N>& w, const Peer& p) noexcept {
    w.u32(p.enginePid);
    w.u32(p.receiverPid);
    w.u32(kCapabilities);
    w.u32(0);
    w.u64(p.session);
}

constexpr bool peer(Reader& r, Peer& p) noexcept {
    p.enginePid = r.u32();
    p.receiverPid = r.u32();
    if (r.u32() != kCapabilities || r.u32() != 0) return false;
    p.session = r.u64();
    return p.valid();
}

template <size_t N>
constexpr void provenance(Writer<N>& w, const Provenance& p) noexcept {
    w.u64(p.deviceGeneration);
    w.u64(p.queueGeneration);
    w.u64(p.submitSerial);
    w.u64(p.commandBufferGeneration);
    w.u64(p.recordingGeneration);
    w.u64(p.colorImageGeneration);
    w.u64(p.colorContentGeneration);
    w.u64(p.depthImageGeneration);
    w.u64(p.anbImageGeneration);
    w.u64(p.anbContentGeneration);
    w.u64(p.postSerial);
}

constexpr Provenance provenance(Reader& r) noexcept {
    const auto a = r.u64(), b = r.u64(), c = r.u64(), d = r.u64(), e = r.u64();
    const auto f = r.u64(), g = r.u64(), h = r.u64(), i = r.u64(), j = r.u64(), k = r.u64();
    return {a, b, c, d, e, f, g, h, i, j, k};
}

template <size_t N>
constexpr void conventions(Writer<N>& w, const Conventions& c) noexcept {
    w.u32(uint32_t(c.depth));
    w.u32(c.reserved);
}

constexpr Conventions conventions(Reader& r) noexcept {
    const auto d = DepthConvention(r.u32());
    const auto res = r.u32();
    return {d, res};
}
}  // namespace detail

constexpr auto encode(const Hello& x) noexcept {
    detail::Writer<kHelloBytes> w;
    detail::prefix(w, kHelloMagic, uint32_t(x.kind));
    w.u32(x.enginePid);
    w.u32(x.receiverPid);
    w.u32(x.capabilities);
    w.u32(0);
    w.u64(x.receiverProcessHandle);
    w.u64(x.session);
    return w.bytes;
}

constexpr bool decode(const uint8_t* data, size_t n, Hello& out) noexcept {
    if (!data || n != kHelloBytes) return false;
    detail::Reader r{data};
    Hello x;
    if (!detail::prefix(r, kHelloMagic, n)) return false;
    x.kind = Kind(r.u32());
    x.enginePid = r.u32();
    x.receiverPid = r.u32();
    x.capabilities = r.u32();
    if (r.u32() != 0) return false;
    x.receiverProcessHandle = r.u64();
    x.session = r.u64();
    if (!valid(x)) return false;
    out = x;
    return true;
}

constexpr auto encode(const Request& x) noexcept {
    detail::Writer<kRequestBytes> w;
    detail::prefix(w, kHelloMagic, uint32_t(Kind::Request));
    detail::peer(w, x.peer);
    w.u64(0);
    return w.bytes;
}

constexpr bool decode(const uint8_t* data, size_t n, Request& out) noexcept {
    if (!data || n != kRequestBytes) return false;
    detail::Reader r{data};
    Request x;
    if (!detail::prefix(r, kHelloMagic, n) || r.u32() != uint32_t(Kind::Request) ||
        !detail::peer(r, x.peer) || r.u64() != 0) {
        return false;
    }
    out = x;
    return true;
}

constexpr auto encode(const Control& x) noexcept {
    detail::Writer<kControlBytes> w;
    detail::prefix(w, kHelloMagic, uint32_t(x.kind));
    detail::peer(w, x.peer);
    w.u64(x.nonce);
    w.u64(x.receiverProcessHandle);
    w.u64(0);
    return w.bytes;
}

constexpr bool decode(const uint8_t* data, size_t n, Control& out) noexcept {
    if (!data || n != kControlBytes) return false;
    detail::Reader r{data};
    Control x;
    if (!detail::prefix(r, kHelloMagic, n)) return false;
    x.kind = Kind(r.u32());
    if (!detail::peer(r, x.peer)) return false;
    x.nonce = r.u64();
    x.receiverProcessHandle = r.u64();
    if (r.u64() != 0 || !valid(x)) return false;
    out = x;
    return true;
}

constexpr auto encode(const Bundle& x) noexcept {
    detail::Writer<kBundleBytes> w;
    detail::prefix(w, kBundleMagic, kCapabilities);
    w.token(x.token);
    w.u64(x.adapter);
    w.u32(x.width);
    w.u32(x.height);
    w.u32(uint32_t(x.resources.size()));
    w.u32(x.flags);
    w.u32(x.sourceDepthWidth);
    w.u32(x.sourceDepthHeight);
    w.u32(x.depthWriteDraws);
    w.u32(x.slotIndex);
    detail::provenance(w, x.provenance);
    detail::conventions(w, x.conventions);
    for (const auto& s : x.resources) {
        w.u32(uint32_t(s.role));
        w.u32(uint32_t(s.format));
        w.id(s.object);
        w.id(s.allocation);
        w.u64(s.allocationBytes);
        w.u64(s.payloadBytes);
        w.u64(s.receiverHandle);
        w.u64(0);
    }
    w.fence(x.ready);
    w.fence(x.retired);
    return w.bytes;
}

constexpr bool decode(const uint8_t* data, size_t n, Bundle& out) noexcept {
    if (!data || n != kBundleBytes) return false;
    detail::Reader r{data};
    Bundle x;
    if (!detail::prefix(r, kBundleMagic, n) || r.u32() != kCapabilities) return false;
    x.token = r.token();
    x.adapter = r.u64();
    x.width = r.u32();
    x.height = r.u32();
    if (r.u32() != uint32_t(x.resources.size())) return false;
    x.flags = r.u32();
    x.sourceDepthWidth = r.u32();
    x.sourceDepthHeight = r.u32();
    x.depthWriteDraws = r.u32();
    x.slotIndex = r.u32();
    x.provenance = detail::provenance(r);
    x.conventions = detail::conventions(r);
    for (auto& s : x.resources) {
        s.role = Role(r.u32());
        s.format = Format(r.u32());
        s.object = r.id();
        s.allocation = r.id();
        s.allocationBytes = r.u64();
        s.payloadBytes = r.u64();
        s.receiverHandle = r.u64();
        if (r.u64() != 0) return false;
    }
    x.ready = r.fence();
    x.retired = r.fence();
    if (!valid(x)) return false;
    out = x;
    return true;
}

constexpr auto encode(const Ack& x) noexcept {
    detail::Writer<kAckBytes> w;
    detail::prefix(w, kAckMagic, uint32_t(x.disposition));
    w.token(x.token);
    w.id(x.retiredObject);
    w.u64(x.retiredValue);
    w.u64(0);
    return w.bytes;
}

constexpr bool decode(const uint8_t* data, size_t n, Ack& out) noexcept {
    if (!data || n != kAckBytes) return false;
    detail::Reader r{data};
    Ack x;
    if (!detail::prefix(r, kAckMagic, n)) return false;
    x.disposition = Disposition(r.u32());
    x.token = r.token();
    x.retiredObject = r.id();
    x.retiredValue = r.u64();
    if (r.u64() != 0 || !valid(x)) return false;
    out = x;
    return true;
}

static_assert(kRequestBytes == kHelloBytes && kRequestBytes == 16 + 24 + 8);
static_assert(kControlBytes == 16 + 24 + 8 * 3);
static_assert(kResourceBytes == 8 + 16 * 2 + 8 * 4);
static_assert(kBundleBytes == 56 + 16 + 11 * 8 + 8 + 2 * kResourceBytes + 2 * 32);
static_assert(kBundleBytes % 8 == 0);
static_assert(kAckBytes == 16 + 16 + 16 + 8 + 8);

static_assert(std::is_trivially_copyable_v<Id> && std::is_standard_layout_v<Id>);
static_assert(std::is_trivially_copyable_v<Token> && std::is_standard_layout_v<Token>);
static_assert(std::is_trivially_copyable_v<Fence> && std::is_standard_layout_v<Fence>);
static_assert(std::is_trivially_copyable_v<Hello> && std::is_standard_layout_v<Hello>);
static_assert(std::is_trivially_copyable_v<Peer> && std::is_standard_layout_v<Peer>);
static_assert(std::is_trivially_copyable_v<Request> && std::is_standard_layout_v<Request>);
static_assert(std::is_trivially_copyable_v<Control> && std::is_standard_layout_v<Control>);
static_assert(std::is_trivially_copyable_v<Provenance> && std::is_standard_layout_v<Provenance>);
static_assert(std::is_trivially_copyable_v<Conventions> && std::is_standard_layout_v<Conventions>);
static_assert(std::is_trivially_copyable_v<Resource> && std::is_standard_layout_v<Resource>);
static_assert(std::is_trivially_copyable_v<Bundle> && std::is_standard_layout_v<Bundle>);
static_assert(std::is_trivially_copyable_v<Ack> && std::is_standard_layout_v<Ack>);

// Single connection, single owning thread. Any invalid transition is terminal.
// Before handling a request, caller pins its loaded engine + authenticated
// private pipe peer. Nonces are fresh nonzero OS-generated random values;
// this class checks echoes but is not an OS identity or randomness provider.
class EngineHandshake {
    enum class Stage { Request, Proof, ReadyAck, Complete, Failed };
    Peer p_;
    uint64_t nonce_ = 0;
    Stage stage_ = Stage::Failed;
    bool fail() noexcept {
        stage_ = Stage::Failed;
        return false;
    }

public:
    EngineHandshake(const Hello& sent, uint32_t pinnedReceiverPid, bool candidateMode) noexcept
        : p_{sent.enginePid, pinnedReceiverPid, sent.session} {
        if (candidateMode && valid(sent) && sent.kind == Kind::Engine && p_.valid()) stage_ = Stage::Request;
    }
    EngineHandshake(const EngineHandshake&) = delete;
    EngineHandshake& operator=(const EngineHandshake&) = delete;

    bool challenge(const Request& req, uint64_t freshNonce, Control& out) noexcept {
        if (stage_ != Stage::Request || !valid(req) || !(req.peer == p_) || freshNonce == 0 ||
            freshNonce == p_.session) {
            return fail();
        }
        nonce_ = freshNonce;
        out = {Kind::Challenge, p_, nonce_, 0};
        stage_ = Stage::Proof;
        return true;
    }

    // Verifier must pin/check the actual OS process named by the duplicated
    // handle against the independently pinned live receiver, not trust its PID.
    template <class Verify>
    bool acceptProof(const Control& c, Verify&& verify, Control& out) {
        if (stage_ != Stage::Proof || !valid(c) || c.kind != Kind::Proof || !(c.peer == p_) ||
            c.nonce != nonce_) {
            return fail();
        }
        // Poison the transcript before invoking caller code (exceptions/reentry).
        stage_ = Stage::Failed;
        if (!verify(c.receiverProcessHandle, p_.receiverPid)) return false;
        out = {Kind::Ready, p_, nonce_, 0};
        stage_ = Stage::ReadyAck;
        return true;
    }

    bool acceptReadyAck(const Control& c) noexcept {
        if (stage_ != Stage::ReadyAck || !valid(c) || c.kind != Kind::ReadyAck || !(c.peer == p_) ||
            c.nonce != nonce_) {
            return fail();
        }
        stage_ = Stage::Complete;
        return true;
    }

    uint64_t admittedSession() const noexcept { return stage_ == Stage::Complete ? p_.session : 0; }
};

class ReceiverHandshake {
    enum class Stage { Request, Challenge, Proof, Ready, AckWrite, Complete, Failed };
    Peer p_;
    uint64_t nonce_ = 0;
    Stage stage_ = Stage::Failed;
    bool fail() noexcept {
        stage_ = Stage::Failed;
        return false;
    }

public:
    ReceiverHandshake(const Hello& got, uint32_t pinnedEnginePid, uint32_t selfPid, bool candidateMode) noexcept
        : p_{pinnedEnginePid, selfPid, got.session} {
        if (candidateMode && valid(got) && got.kind == Kind::Engine &&
            got.enginePid == pinnedEnginePid && p_.valid()) {
            stage_ = Stage::Request;
        }
    }
    ReceiverHandshake(const ReceiverHandshake&) = delete;
    ReceiverHandshake& operator=(const ReceiverHandshake&) = delete;

    bool request(Request& out) noexcept {
        if (stage_ != Stage::Request) return fail();
        out = {p_};
        stage_ = Stage::Challenge;
        return true;
    }

    bool acceptChallenge(const Control& c) noexcept {
        if (stage_ != Stage::Challenge || !valid(c) || c.kind != Kind::Challenge || !(c.peer == p_)) {
            return fail();
        }
        nonce_ = c.nonce;
        stage_ = Stage::Proof;
        return true;
    }

    // Duplicate into the already pinned engine ONLY after acceptChallenge.
    bool proof(uint64_t duplicateIntoEngine, Control& out) noexcept {
        if (stage_ != Stage::Proof || !validHandle(duplicateIntoEngine)) return fail();
        out = {Kind::Proof, p_, nonce_, duplicateIntoEngine};
        stage_ = Stage::Ready;
        return true;
    }

    bool acceptReady(const Control& c, Control& out) noexcept {
        if (stage_ != Stage::Ready || !valid(c) || c.kind != Kind::Ready || !(c.peer == p_) ||
            c.nonce != nonce_) {
            return fail();
        }
        out = {Kind::ReadyAck, p_, nonce_, 0};
        stage_ = Stage::AckWrite;
        return true;
    }

    bool ackWritten(bool completeWrite) noexcept {
        if (stage_ != Stage::AckWrite || !completeWrite) return fail();
        stage_ = Stage::Complete;
        return true;
    }

    uint64_t admittedSession() const noexcept { return stage_ == Stage::Complete ? p_.session : 0; }
};

// Independent per-connection ring ledger supporting up to kMaxPendingBundles (3)
// in-flight bundles keyed by token.capture and slotIndex.
class Ledger {
    struct Entry {
        bool occupied = false;
        Bundle bundle{};
    };
    uint64_t session_ = 0;
    uint64_t last_ = 0;
    std::array<Entry, kMaxPendingBundles> slots_{};

public:
    explicit Ledger(const EngineHandshake& h) noexcept : session_(h.admittedSession()) {}
    explicit Ledger(const ReceiverHandshake& h) noexcept : session_(h.admittedSession()) {}
    Ledger(const Ledger&) = delete;
    Ledger& operator=(const Ledger&) = delete;

    bool offer(const Bundle& b) noexcept {
        if (session_ == 0 || !valid(b) || b.token.session != session_ || b.token.capture <= last_) {
            return false;
        }
        auto& slot = slots_[b.slotIndex];
        if (slot.occupied) return false;
        for (const auto& s : slots_) {
            if (s.occupied && s.bundle.retired.object == b.retired.object &&
                s.bundle.retired.value == b.retired.value) {
                return false;
            }
        }
        slot.occupied = true;
        slot.bundle = b;
        last_ = b.token.capture;
        return true;
    }

    bool confirm(const Ack& a) noexcept {
        if (session_ == 0 || !valid(a)) return false;
        for (auto& slot : slots_) {
            if (slot.occupied && matches(slot.bundle, a)) {
                slot.occupied = false;
                slot.bundle = {};
                return true;
            }
        }
        return false;
    }

    size_t pendingCount() const noexcept {
        size_t n = 0;
        for (const auto& slot : slots_) {
            if (slot.occupied) ++n;
        }
        return n;
    }
};

}  // namespace modavd::capture_v4
