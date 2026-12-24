// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "gfxstream/host/explicit_render_input_contract.h"

namespace modavd::frame_inputs::ipc {

// Host-only pipe ABI. Never expose on a guest port or the pixel mapping.
// Integers here name receiver-owned, DuplicateHandle-transferred Win32
// handles, not native pointers, guest handles, or sender HANDLE values.
// Decoding alone is NOT authentication, does not own or close any HANDLE,
// and cannot publish a Submission or authorize SDK calls.
constexpr uint32_t kPresentMagic = 0x3150464d; // MFP1
constexpr uint32_t kAckMagic = 0x3141464d; // MFA1
constexpr uint32_t kHelloMagic = 0x4850464d; // MFPH
constexpr size_t kHelloBytes=32;
constexpr uint32_t kIpcVersion = 1;
constexpr size_t kPresentBytes = 1024, kAckBytes = 48;
static_assert(kPresentBytes == 16 + 60 + 24 + kWireBytes + kRoles * 88 + 2 * 32);
static_assert(kAckBytes == 16 + 24 + 8);

struct PresentToken {
    uint64_t epoch=0, frame=0, serial=0;
    bool valid() const noexcept { return epoch && frame && serial; }
    bool operator==(const PresentToken& b) const noexcept {
        return epoch==b.epoch && frame==b.frame && serial==b.serial;
    }
};
struct ResourceTransfer {
    ObjectId object{}, allocation{};
    uint64_t allocationOffset=0, allocationBytes=0;
    uint32_t width=0,height=0,samples=0,mips=0,layers=0;
    Role role=Role::Count;
    Format format=Format::Rgba8Unorm;
    Layout layout=Layout::Undefined;
    uint64_t receiverHandle=0;
};
struct TimelineTransfer {
    ObjectId object{};
    uint64_t value=0, receiverHandle=0;
};
struct PresentPacket {
    Producer producer{};
    PresentToken token{};
    FrameMetadata metadata{};
    std::array<ResourceTransfer,kRoles> resources{};
    TimelineTransfer ready{}, retired{};
};
// Retired means consumer completed or skipped and its GPU accesses are
// drained. Close all transferred handle ownership before ACK. The exporter
// still checks its own ready/retired timelines before releasing registry pins.
enum class Disposition:uint32_t { Presented=1, Dropped=2, Rejected=3, NeverConsumed=4 };
enum class HelloKind:uint32_t { Engine=1, Receiver=2 };
struct Hello {
    HelloKind kind=HelloKind::Engine;
    uint32_t enginePid=0, receiverPid=0;
    // Receiver process handle duplicated INTO the exact engine process,
    // by a receiver already authenticated on the inherited pipe.
    uint64_t receiverHandle=0;
};
struct RetireAck {
    PresentToken token{};
    Disposition disposition=Disposition::Rejected;
    uint64_t retiredValue=0;
};

namespace wire {
template<size_t N> struct Writer {
    std::array<uint8_t,N> b{};
    size_t off=0;
    void u32(uint32_t x){for(unsigned i=0;i<4;++i)b[off++]=uint8_t(x>>(8*i));}
    void u64(uint64_t x){for(unsigned i=0;i<8;++i)b[off++]=uint8_t(x>>(8*i));}
    void object(const ObjectId& o){u64(o.id);u64(o.generation);}
    void token(const PresentToken& t){u64(t.epoch);u64(t.frame);u64(t.serial);}
    void producer(const Producer& p){
        u64(p.instance);u64(p.channel);u64(p.device);u64(p.generation);
        u64(p.adapter);u64(p.surface);u64(p.surfaceGeneration);u32(p.queueFamily);
    }
    template<size_t M> void bytes(const std::array<uint8_t,M>& x){
        std::copy(x.begin(),x.end(),b.begin()+off);off+=M;
    }
};
struct Reader {
    const uint8_t* b;size_t off=0;
    uint32_t u32(){uint32_t x=0;for(unsigned i=0;i<4;++i)x|=uint32_t(b[off++])<<(8*i);return x;}
    uint64_t u64(){uint64_t x=0;for(unsigned i=0;i<8;++i)x|=uint64_t(b[off++])<<(8*i);return x;}
    ObjectId object(){return {u64(),u64()};}
    PresentToken token(){return {u64(),u64(),u64()};}
    Producer producer(){
        Producer p;p.instance=u64();p.channel=u64();p.device=u64();p.generation=u64();
        p.adapter=u64();p.surface=u64();p.surfaceGeneration=u64();p.queueFamily=u32();return p;
    }
};
} // namespace wire

inline bool validHandle(uint64_t h) noexcept { return h && h!=UINT64_MAX; }
inline bool validPacket(const PresentPacket& p) noexcept {
    if(!p.producer.valid()||!p.token.valid()||p.metadata.epoch!=p.token.epoch||
       p.metadata.frame!=p.token.frame||!validMetadata(p.metadata)) return false;
    std::array<uint64_t,kRoles+2> handles{};
    size_t hc=0;
    auto addHandle=[&](uint64_t h){
        if(!validHandle(h)||std::find(handles.begin(),handles.begin()+hc,h)!=handles.begin()+hc)return false;
        handles[hc++]=h;return true;
    };
    for(size_t i=0;i<kRoles;++i){
        const auto& r=p.resources[i];
        if(r.role!=Role(i)||!r.object.valid()||!r.allocation.valid()||
           !r.allocationBytes||r.allocationOffset>UINT64_MAX-r.allocationBytes||
           r.width!=p.metadata.renderWidth||r.height!=p.metadata.renderHeight||
           r.samples!=1||r.mips!=1||r.layers!=1||!addHandle(r.receiverHandle))return false;
        if(r.role==Role::Depth){
            if(!((r.format==Format::D32Float&&r.layout==Layout::DepthRead)||
                 (r.format==Format::R32Float&&r.layout==Layout::ShaderRead)))return false;
        } else if(r.layout!=Layout::ShaderRead||
            r.format!=(r.role==Role::PreHudColor?Format::Rgba8Unorm:
                       r.role==Role::Motion?Format::Rg32Float:Format::R8Unorm))return false;
        for(size_t j=0;j<i;++j){
            const auto& q=p.resources[j];
            if(r.object==q.object||
               (r.allocation==q.allocation&&r.allocationOffset<q.allocationOffset+q.allocationBytes&&
                q.allocationOffset<r.allocationOffset+r.allocationBytes))return false;
        }
    }
    return p.ready.object.valid()&&p.retired.object.valid()&&!(p.ready.object==p.retired.object)&&
           p.ready.value&&p.retired.value&&addHandle(p.ready.receiverHandle)&&addHandle(p.retired.receiverHandle);
}

inline std::array<uint8_t,kHelloBytes> encodeHello(const Hello& h) {
    wire::Writer<kHelloBytes> w;
    w.u32(kHelloMagic);w.u32(kIpcVersion);w.u32(kHelloBytes);w.u32(uint32_t(h.kind));
    w.u32(h.enginePid);w.u32(h.receiverPid);w.u64(h.receiverHandle);return w.b;
}
inline bool decodeHello(const uint8_t* bytes,size_t len,Hello& out) {
    if(!bytes||len!=kHelloBytes)return false;
    wire::Reader r{bytes};
    if(r.u32()!=kHelloMagic||r.u32()!=kIpcVersion||r.u32()!=kHelloBytes)return false;
    const uint32_t kind=r.u32();if(kind<1||kind>2)return false;
    Hello h;h.kind=HelloKind(kind);h.enginePid=r.u32();h.receiverPid=r.u32();h.receiverHandle=r.u64();
    if(!h.enginePid||r.off!=len)return false;
    if(h.kind==HelloKind::Engine ? (h.receiverPid||h.receiverHandle) :
       (!h.receiverPid||h.receiverPid==h.enginePid||!validHandle(h.receiverHandle)))return false;
    out=h;return true;
}
inline std::array<uint8_t,kPresentBytes> encodePresent(const PresentPacket& p) {
    wire::Writer<kPresentBytes> w;
    w.u32(kPresentMagic);w.u32(kIpcVersion);w.u32(kPresentBytes);w.u32(0);
    w.producer(p.producer);w.token(p.token);w.bytes(encodeMetadata(p.metadata));
    for(const auto& r:p.resources){
        w.object(r.object);w.object(r.allocation);w.u64(r.allocationOffset);w.u64(r.allocationBytes);
        w.u32(r.width);w.u32(r.height);w.u32(r.samples);w.u32(r.mips);w.u32(r.layers);
        w.u32(uint32_t(r.role));w.u32(uint32_t(r.format));w.u32(uint32_t(r.layout));w.u64(r.receiverHandle);
    }
    for(const auto* t:{&p.ready,&p.retired}){
        w.object(t->object);w.u64(t->value);w.u64(t->receiverHandle);
    }
    return w.b;
}
inline bool decodePresent(const uint8_t* bytes,size_t len,PresentPacket& out) {
    if(!bytes||len!=kPresentBytes)return false;
    wire::Reader r{bytes};
    if(r.u32()!=kPresentMagic||r.u32()!=kIpcVersion||r.u32()!=kPresentBytes||r.u32()!=0)return false;
    PresentPacket p;p.producer=r.producer();p.token=r.token();
    if(!decodeMetadata(bytes+r.off,kWireBytes,p.metadata))return false;
    r.off+=kWireBytes;
    for(auto& x:p.resources){
        x.object=r.object();x.allocation=r.object();x.allocationOffset=r.u64();x.allocationBytes=r.u64();
        x.width=r.u32();x.height=r.u32();x.samples=r.u32();x.mips=r.u32();x.layers=r.u32();
        const auto role=r.u32(),format=r.u32(),layout=r.u32();
        if(role>=uint32_t(Role::Count)||format>uint32_t(Format::R8Unorm)||layout>uint32_t(Layout::DepthRead))return false;
        x.role=Role(role);x.format=Format(format);x.layout=Layout(layout);x.receiverHandle=r.u64();
    }
    for(auto* t:{&p.ready,&p.retired}){t->object=r.object();t->value=r.u64();t->receiverHandle=r.u64();}
    if(r.off!=len||!validPacket(p))return false;
    out=std::move(p);return true;
}
inline std::array<uint8_t,kAckBytes> encodeAck(const RetireAck& a){
    wire::Writer<kAckBytes> w;
    w.u32(kAckMagic);w.u32(kIpcVersion);w.u32(kAckBytes);w.u32(uint32_t(a.disposition));
    w.token(a.token);w.u64(a.retiredValue);return w.b;
}
inline bool decodeAck(const uint8_t* bytes,size_t len,RetireAck& out){
    if(!bytes||len!=kAckBytes)return false;
    wire::Reader r{bytes};
    if(r.u32()!=kAckMagic||r.u32()!=kIpcVersion||r.u32()!=kAckBytes)return false;
    const auto disp=r.u32();if(disp<1||disp>4)return false;
    RetireAck a;a.disposition=Disposition(disp);a.token=r.token();a.retiredValue=r.u64();
    if(!a.token.valid()||!a.retiredValue||r.off!=len)return false;
    out=a;return true;
}

// Per authenticated connection, never reset merely on a malformed packet.
// New sessions require a new launcher-owned channel. Receiver may drop older
// pending frames but must never acquire or replay an older serial/epoch/frame.
// No timestamps are compared to an unrelated RGB capture.
class ReceiveOrder {
public:
    bool accept(const PresentPacket& p) noexcept {
        if(!validPacket(p))return false;
        if(mBound&&!(mProducer==p.producer))return false;
        if(mLast.valid()&&(p.token.serial<=mLast.serial||p.token.epoch<mLast.epoch||
           (p.token.epoch==mLast.epoch&&p.token.frame<=mLast.frame)))return false;
        mProducer=p.producer;mBound=true;mLast=p.token;return true;
    }
private:
    Producer mProducer{};
    PresentToken mLast{};
    bool mBound=false;
};
} // namespace modavd::frame_inputs::ipc
