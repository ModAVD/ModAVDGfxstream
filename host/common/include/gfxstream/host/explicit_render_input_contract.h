// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>

namespace modavd::frame_inputs {

// Transport-neutral V1 metadata. Explicit little-endian serialization; no
// handles, addresses, PID, credentials or trust asserted by guest bytes.
constexpr uint32_t kMagic = 0x3149464d;  // "MFI1"
constexpr uint32_t kVersion = 1;
constexpr uint32_t kWireBytes = 420;
static_assert(kWireBytes==16+32+16+28+4*64+4*12+24);
enum Flag : uint32_t {
    Reset = 1u, DepthInverted = 2u, Orthographic = 4u,
    CameraMotionIncluded = 8u, MotionJittered = 16u, SeparateUi = 32u, NoHud = 64u,
};
constexpr uint32_t kFlags = Reset | DepthInverted | Orthographic |
                            CameraMotionIncluded | MotionJittered | SeparateUi | NoHud;
using Mat4 = std::array<float,16>;
using Vec3 = std::array<float,3>;
struct FrameMetadata {
    uint32_t flags = 0;
    uint64_t epoch = 0, frame = 0, previous = 0, timestampNs = 0;
    uint32_t renderWidth = 0, renderHeight = 0, outputWidth = 0, outputHeight = 0;
    float jitterX = 0, jitterY = 0, mvScaleX = 0, mvScaleY = 0;
    float deltaMs = 0, exposure = 0, preExposure = 0;
    // Row-major, non-jittered matrices. Vulkan/D3D normalized [0,1] depth;
    // current->previous motion in top-left pixel units, excludes jitter.
    Mat4 cameraViewToClip{}, clipToCameraView{}, clipToPrevClip{}, prevClipToClip{};
    Vec3 cameraPos{}, cameraUp{}, cameraRight{}, cameraFwd{};
    float cameraNear = 0, cameraFar = 0, cameraFov = 0, cameraAspect = 0;
    float pinholeX = 0, pinholeY = 0;
};

namespace detail {
struct Writer {
    std::array<uint8_t,kWireBytes> b{};
    size_t at=0;
    void u32(uint32_t x){for(unsigned i=0;i<4;++i)b[at++]=uint8_t(x>>(i*8));}
    void u64(uint64_t x){for(unsigned i=0;i<8;++i)b[at++]=uint8_t(x>>(i*8));}
    void f(float v){static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559);
        uint32_t x;std::memcpy(&x,&v,4);u32(x);}
    template<size_t N> void a(const std::array<float,N>& v){for(float x:v)f(x);}
};
struct Reader {
    const uint8_t* b; size_t at=0;
    uint32_t u32(){uint32_t x=0;for(unsigned i=0;i<4;++i)x|=uint32_t(b[at++])<<(i*8);return x;}
    uint64_t u64(){uint64_t x=0;for(unsigned i=0;i<8;++i)x|=uint64_t(b[at++])<<(i*8);return x;}
    float f(){uint32_t x=u32();float v;std::memcpy(&v,&x,4);return v;}
    template<size_t N> void a(std::array<float,N>& v){for(auto& x:v)x=f();}
};
inline bool finiteBound(float x,float max){return std::isfinite(x)&&std::abs(x)<=max;}
template<size_t N> bool finite(const std::array<float,N>& a,float bound=1.e8f){
    for(float x:a)if(!finiteBound(x,bound))return false;
    return true;
}
inline bool inverse(const Mat4& a,const Mat4& b){
    if(!finite(a)||!finite(b))return false;
    for(size_t r=0;r<4;++r)for(size_t c=0;c<4;++c){
        double sum=0;
        for(size_t k=0;k<4;++k)sum+=double(a[4*r+k])*b[4*k+c];
        if(std::abs(sum-(r==c?1.:0.))>0.02)return false;
    }
    return true;
}
inline double dot(const Vec3& a,const Vec3& b){
    return double(a[0])*b[0]+double(a[1])*b[1]+double(a[2])*b[2];
}
inline bool unitFrame(const Vec3& a,const Vec3& b,const Vec3& c){
    return finite(a,2)&&finite(b,2)&&finite(c,2)&&
        std::abs(dot(a,a)-1)<.02&&std::abs(dot(b,b)-1)<.02&&std::abs(dot(c,c)-1)<.02&&
        std::abs(dot(a,b))<.02&&std::abs(dot(a,c))<.02&&std::abs(dot(b,c))<.02;
}
inline bool nearlyEqual(float a,float b){return std::isfinite(a)&&std::abs(a-b)<=std::max(1.e-7f,std::abs(b)*.001f);}
}

inline std::array<uint8_t,kWireBytes> encodeMetadata(const FrameMetadata& m){
    detail::Writer w;
    w.u32(kMagic);w.u32(kVersion);w.u32(kWireBytes);w.u32(m.flags);
    w.u64(m.epoch);w.u64(m.frame);w.u64(m.previous);w.u64(m.timestampNs);
    w.u32(m.renderWidth);w.u32(m.renderHeight);w.u32(m.outputWidth);w.u32(m.outputHeight);
    w.f(m.jitterX);w.f(m.jitterY);w.f(m.mvScaleX);w.f(m.mvScaleY);
    w.f(m.deltaMs);w.f(m.exposure);w.f(m.preExposure);
    w.a(m.cameraViewToClip);w.a(m.clipToCameraView);w.a(m.clipToPrevClip);w.a(m.prevClipToClip);
    w.a(m.cameraPos);w.a(m.cameraUp);w.a(m.cameraRight);w.a(m.cameraFwd);
    w.f(m.cameraNear);w.f(m.cameraFar);w.f(m.cameraFov);w.f(m.cameraAspect);
    w.f(m.pinholeX);w.f(m.pinholeY);
    return w.b;
}
inline bool decodeMetadata(const uint8_t* bytes,size_t length,FrameMetadata& m){
    if(!bytes||length!=kWireBytes)return false;
    detail::Reader r{bytes};
    if(r.u32()!=kMagic||r.u32()!=kVersion||r.u32()!=kWireBytes)return false;
    FrameMetadata tmp;
    tmp.flags=r.u32();
    tmp.epoch=r.u64();tmp.frame=r.u64();tmp.previous=r.u64();tmp.timestampNs=r.u64();
    tmp.renderWidth=r.u32();tmp.renderHeight=r.u32();tmp.outputWidth=r.u32();tmp.outputHeight=r.u32();
    tmp.jitterX=r.f();tmp.jitterY=r.f();tmp.mvScaleX=r.f();tmp.mvScaleY=r.f();
    tmp.deltaMs=r.f();tmp.exposure=r.f();tmp.preExposure=r.f();
    r.a(tmp.cameraViewToClip);r.a(tmp.clipToCameraView);r.a(tmp.clipToPrevClip);r.a(tmp.prevClipToClip);
    r.a(tmp.cameraPos);r.a(tmp.cameraUp);r.a(tmp.cameraRight);r.a(tmp.cameraFwd);
    tmp.cameraNear=r.f();tmp.cameraFar=r.f();tmp.cameraFov=r.f();tmp.cameraAspect=r.f();
    tmp.pinholeX=r.f();tmp.pinholeY=r.f();
    if(r.at!=length)return false;
    m=tmp;return true;
}

struct Limits {
    uint32_t maxRenderWidth=4096,maxRenderHeight=4096,maxOutputWidth=4096,maxOutputHeight=4096;
    uint64_t maxRenderPixels=uint64_t{3840}*2160,maxOutputPixels=uint64_t{3840}*2160;
    // V1 supports only explicit no-HUD producers; separate UI color/alpha
    // composition must be independently negotiated by a future version.
};
inline bool validMetadata(const FrameMetadata& m,const Limits& l={}){
    if((m.flags&~kFlags)||!(m.flags&CameraMotionIncluded)||(m.flags&MotionJittered)||
       !(m.flags&NoHud)||(m.flags&SeparateUi)||!m.epoch||!m.frame||!m.timestampNs)return false;
    if(!m.renderWidth||!m.renderHeight||!m.outputWidth||!m.outputHeight||
       m.renderWidth>l.maxRenderWidth||m.renderHeight>l.maxRenderHeight||
       m.outputWidth>l.maxOutputWidth||m.outputHeight>l.maxOutputHeight||
       uint64_t(m.renderWidth)*m.renderHeight>l.maxRenderPixels||
       uint64_t(m.outputWidth)*m.outputHeight>l.maxOutputPixels||
       m.outputWidth<m.renderWidth||m.outputHeight<m.renderHeight)return false;
    if(!detail::finiteBound(m.jitterX,.5f)||!detail::finiteBound(m.jitterY,.5f)||
       !detail::nearlyEqual(m.mvScaleX,1.f/float(m.renderWidth))||
       !detail::nearlyEqual(m.mvScaleY,1.f/float(m.renderHeight))||
       !std::isfinite(m.deltaMs)||m.deltaMs<=0||m.deltaMs>1000||
       !std::isfinite(m.exposure)||m.exposure<=0||m.exposure>1.e6f||
       !std::isfinite(m.preExposure)||m.preExposure<=0||m.preExposure>1.e6f)return false;
    if(!detail::inverse(m.cameraViewToClip,m.clipToCameraView)||
       !detail::inverse(m.clipToCameraView,m.cameraViewToClip)||
       !detail::inverse(m.clipToPrevClip,m.prevClipToClip)||
       !detail::inverse(m.prevClipToClip,m.clipToPrevClip)||
       !detail::finite(m.cameraPos)||!detail::unitFrame(m.cameraUp,m.cameraRight,m.cameraFwd))return false;
    if(!std::isfinite(m.cameraNear)||!std::isfinite(m.cameraFar)||
       m.cameraNear<0||(!(m.flags&Orthographic)&&m.cameraNear<=0)||m.cameraFar<=m.cameraNear||
       !std::isfinite(m.cameraFov)||m.cameraFov<0||m.cameraFov>=3.141593f||
       (!(m.flags&Orthographic)&&m.cameraFov<=0)||
       !detail::nearlyEqual(m.cameraAspect,float(m.renderWidth)/float(m.renderHeight))||
       !detail::finiteBound(m.pinholeX,1.f)||!detail::finiteBound(m.pinholeY,1.f))return false;
    return true;
}

// These keys originate solely from the authenticated instance control plane
// and graphics backend's device/resource registry; they are NEVER decoded
// from a guest metadata packet. Channel registration must be authorized by
// user and bound to the opted-in app/device by a trusted guest broker.
// The core is not itself an authenticator.
struct Producer {
    uint64_t instance=0,channel=0,device=0,generation=0,adapter=0,surface=0,surfaceGeneration=0;
    uint32_t queueFamily=0;
    bool valid()const{return instance&&channel&&device&&generation&&adapter&&surface&&surfaceGeneration&&queueFamily!=UINT32_MAX;}
    bool operator==(const Producer& p)const{
        return instance==p.instance&&channel==p.channel&&device==p.device&&generation==p.generation&&adapter==p.adapter&&surface==p.surface&&surfaceGeneration==p.surfaceGeneration&&queueFamily==p.queueFamily;
    }
};
// Trusted control-plane result, not a decoded guest claim. The adapter
// must prove the actual negotiated driver implements the dedicated command
// and resource registry; stock VK_EXT_debug_utils is NOT this protocol.
struct Negotiation {
    uint32_t version=0;
    bool userEnabled=false, appAuthorized=false, driverProtocol=false;
    bool typedResourceRegistry=false, gpuTimelines=false, displayBinding=false;
    bool valid()const{return version==kVersion&&userEnabled&&appAuthorized&&driverProtocol&&
        typedResourceRegistry&&gpuTimelines&&displayBinding;}
};
struct ObjectId {
    uint64_t id=0,generation=0;
    bool valid()const{return id&&generation;}
    bool operator==(const ObjectId& o)const{return id==o.id&&generation==o.generation;}
};
enum class Role:uint8_t { PreHudColor, Depth, Motion, MotionValid, HudAlpha, Count };
enum class Format:uint8_t { Rgba8Unorm, D32Float, R32Float, Rg32Float, R8Unorm };
enum class Layout:uint8_t { Undefined, ShaderRead, DepthRead };
constexpr size_t kRoles=size_t(Role::Count);
// Registry-resolved immutable lease of ONE whole image, one mip/layer/sample.
// If alias allocation provenance is unknown, reject rather than guess.
struct Resource {
    Role role=Role::Count; Format format=Format::Rgba8Unorm; Layout layout=Layout::Undefined;
    Producer owner{};ObjectId object{},allocation{};
    uint64_t allocationOffset=0,allocationBytes=0;
    uint32_t width=0,height=0,samples=0,mips=0,layers=0;
    bool exportedByProducer=false,sampled=false,stored=false,protectedContent=true;
    // Registry pin owns the actual native resource and allocation lifetime.
    // A packet must never fabricate or deserialize this reference.
    std::shared_ptr<const void> keepAlive{};
};
struct Timeline {
    Producer owner{};ObjectId object{};uint64_t value=0;
    bool trustedShareable=false,protectedContent=true;
    std::shared_ptr<const void> keepAlive{};
};
// Registry-issued matching surface/queue-present token; never supplied
// directly by guest packet. The backend binds this only after observing the
// matching explicit present operation for the authorized producer and frame.
// A timestamp/rgb hash alone cannot prove this correspondence.
struct DisplayFrame {
    Producer owner{};
    uint64_t epoch=0,frame=0,presentSerial=0;
    bool matchedExplicitPresent=false,protectedContent=true;
};
struct Submission {
    FrameMetadata metadata{};
    DisplayFrame display{};
    std::array<Resource,kRoles> resources{};
    Timeline ready{},retired{};
};
inline bool overlap(const Resource& a,const Resource& b){
    if(a.object==b.object)return true;
    if(!(a.allocation==b.allocation))return false;
    // Both ranges were checked for overflow before calling overlap.
    return a.allocationOffset<b.allocationOffset+b.allocationBytes&&
           b.allocationOffset<a.allocationOffset+a.allocationBytes;
}
inline bool validResource(const Resource& r,Role role,const Producer& p,const FrameMetadata& m){
    if(!(r.owner==p)||r.role!=role||!r.object.valid()||!r.allocation.valid()||
       !r.allocationBytes||r.allocationOffset>UINT64_MAX-r.allocationBytes||
       !r.exportedByProducer||!r.sampled||!r.stored||r.protectedContent||!r.keepAlive||
       r.samples!=1||r.mips!=1||r.layers!=1)return false;
    if(r.width!=m.renderWidth||r.height!=m.renderHeight)return false;
    // V1 is deliberately narrow: normalized device depth, no transient,
    // multisampled, packed stencil, or uncertain color/velocity formats.
    if(role==Role::Depth)return
        (r.format==Format::D32Float&&r.layout==Layout::DepthRead)||
        (r.format==Format::R32Float&&r.layout==Layout::ShaderRead);
    if(r.layout!=Layout::ShaderRead)return false;
    if(role==Role::PreHudColor)return r.format==Format::Rgba8Unorm;
    if(role==Role::Motion)return r.format==Format::Rg32Float;
    return (role==Role::MotionValid||role==Role::HudAlpha)&&r.format==Format::R8Unorm;
}
inline bool validTimeline(const Timeline& f,const Producer& p){
    return f.owner==p&&f.object.valid()&&f.value&&f.trustedShareable&&!f.protectedContent&&bool(f.keepAlive);
}
enum class Result { Ok, Unauthorized, InvalidMetadata, InvalidResource, InvalidFence, InvalidDisplay,
                    Sequence, Busy, NeedReset, NotReady, NotFound, Order };

// Serialized on the owning graphics queue/service thread. The methods receive
// registry references and timeline observations ONLY from trusted host code.
// Backing GPU resources remain pinned through the trusted registry references
// copied into each slot. Destroy this session ONLY when drained or after the
// graphics device/queue has been torn down; revoke first on policy change.
class FrameSession {
    enum class State { Free, Pending, Acquired, AwaitRetire };
    struct Slot { State state=State::Free; Submission data{}; bool sdkAuthorized=false; };
    static constexpr size_t kSlots=3;
    Producer producer_;
    Limits limits_;
    Negotiation negotiated_;
    FrameMetadata lastMetadata_{};
    Format lastDepthFormat_=Format::D32Float;
    std::array<Slot,kSlots> slots_{};
    uint64_t epoch_=0,lastFrame_=0,lastTimestamp_=0,lastReady_=0,lastRetired_=0,lastDisplaySerial_=0;
    uint64_t nextConsume_=1;
    ObjectId readyId_{},retireId_{};
    bool revoked_=false,historyGood_=false,inConsume_=false;

    Slot* find(uint64_t epoch,uint64_t frame){
        for(auto& s:slots_)if(s.state!=State::Free&&s.data.metadata.epoch==epoch&&s.data.metadata.frame==frame)return &s;
        return nullptr;
    }
    bool empty()const{for(const auto& s:slots_)if(s.state!=State::Free)return false;return true;}
public:
    // Only the trusted, authorized broker may instantiate a real session.
    explicit FrameSession(Producer p,Negotiation negotiation={},Limits limits={}):producer_(p),limits_(limits),negotiated_(negotiation){}
    FrameSession(const FrameSession&)=delete;
    FrameSession& operator=(const FrameSession&)=delete;
    bool drained()const{return empty();}
    void revoke(){revoked_=true;historyGood_=false;}
    Result submit(const Producer& ingress,const Submission& frame){
        if(revoked_||!negotiated_.valid()||!producer_.valid()||!(ingress==producer_))return Result::Unauthorized;
        const auto& m=frame.metadata;
        if(!validMetadata(m,limits_))return Result::InvalidMetadata;
        const auto& display=frame.display;
        if(!(display.owner==producer_)||display.epoch!=m.epoch||display.frame!=m.frame||
           display.presentSerial<=lastDisplaySerial_||!display.matchedExplicitPresent||
           display.protectedContent)return Result::InvalidDisplay;
        const bool newEpoch=m.epoch!=epoch_;
        if(newEpoch){
            if(m.epoch<=epoch_||m.frame!=1||m.previous!=0||!(m.flags&Reset))return Result::Sequence;
            if(!empty()||inConsume_)return Result::Busy;
        }else{
            if(lastFrame_==UINT64_MAX||m.frame!=lastFrame_+1||m.previous!=lastFrame_||
               m.timestampNs<=lastTimestamp_)return Result::Sequence;
            const bool discontinuity=m.renderWidth!=lastMetadata_.renderWidth||
                m.renderHeight!=lastMetadata_.renderHeight||m.outputWidth!=lastMetadata_.outputWidth||
                m.outputHeight!=lastMetadata_.outputHeight||
                ((m.flags^lastMetadata_.flags)&(DepthInverted|Orthographic))||
                frame.resources[size_t(Role::Depth)].format!=lastDepthFormat_;
            if(discontinuity&&!(m.flags&Reset))return Result::NeedReset;
            const double elapsed=double(m.timestampNs-lastTimestamp_)*1.e-6;
            // Ordinary uninterrupted frames must agree with measured guest timestamp.
            if(!(m.flags&Reset)&&std::abs(elapsed-double(m.deltaMs))>std::max(2.,elapsed*.1))
                return Result::InvalidMetadata;
        }
        for(size_t i=0;i<kRoles;++i){
            const auto& r=frame.resources[i];
            if(!validResource(r,Role(i),producer_,m))return Result::InvalidResource;
            for(size_t j=0;j<i;++j)if(overlap(r,frame.resources[j]))return Result::InvalidResource;
            for(const auto& s:slots_)if(s.state!=State::Free)
                for(const auto& old:s.data.resources)if(overlap(r,old))return Result::Busy;
        }
        if(!validTimeline(frame.ready,producer_)||!validTimeline(frame.retired,producer_)||
           frame.ready.object==frame.retired.object||frame.ready.value<=lastReady_||
           frame.retired.value<=lastRetired_||
           (readyId_.valid()&&(!(readyId_==frame.ready.object)||!(retireId_==frame.retired.object))))
            return Result::InvalidFence;
        auto free=std::find_if(slots_.begin(),slots_.end(),[](const Slot& s){return s.state==State::Free;});
        if(free==slots_.end())return Result::Busy;
        // Commit only after every check; reject does not mutate temporal state.
        if(newEpoch){epoch_=m.epoch;nextConsume_=1;historyGood_=false;}
        lastFrame_=m.frame;lastTimestamp_=m.timestampNs;lastDisplaySerial_=frame.display.presentSerial;lastMetadata_=m;lastDepthFormat_=frame.resources[size_t(Role::Depth)].format;lastReady_=frame.ready.value;lastRetired_=frame.retired.value;
        readyId_=frame.ready.object;retireId_=frame.retired.object;
        free->data=frame;free->state=State::Pending;
        return Result::Ok;
    }
    // observedReady is the actual host timeline (or the host's verified
    // queue wait) for this resource, not a guest-supplied readiness boolean.
    // consumeForSdk=false is an explicit ordinary-display/drop path; it
    // permits ordered draining after revocation or invalid temporal history.
    Result acquire(uint64_t epoch,uint64_t frame,const Timeline& observedReady,bool consumeForSdk=true){
        auto* slot=find(epoch,frame);if(!slot)return Result::NotFound;
        if(slot->state!=State::Pending||inConsume_||epoch!=epoch_||frame!=nextConsume_)return Result::Order;
        if(!validTimeline(observedReady,producer_)||!(observedReady.object==slot->data.ready.object)||
           observedReady.value<slot->data.ready.value)return Result::NotReady;
        if(consumeForSdk&&(revoked_||(!historyGood_&&!(slot->data.metadata.flags&Reset))))return Result::NeedReset;
        inConsume_=true;slot->sdkAuthorized=consumeForSdk;slot->state=State::Acquired;return Result::Ok;
    }
    // After submitting the SDK/ordinary-path work AND scheduling the
    // retirement signal on the consuming GPU queue. A failed/not-evaluated
    // frame breaks history; later frames require an explicit reset.
    Result submitted(uint64_t epoch,uint64_t frame,bool evaluated){
        auto* slot=find(epoch,frame);if(!slot)return Result::NotFound;
        if(slot->state!=State::Acquired||!inConsume_||frame!=nextConsume_)return Result::Order;
        if(evaluated&&(!slot->sdkAuthorized||revoked_))return Result::Unauthorized;
        historyGood_=evaluated&&!revoked_;inConsume_=false;
        nextConsume_=(frame==UINT64_MAX?0:frame+1);slot->state=State::AwaitRetire;return Result::Ok;
    }
    Result retire(uint64_t epoch,uint64_t frame,const Timeline& observedRetired){
        auto* slot=find(epoch,frame);if(!slot)return Result::NotFound;
        if(slot->state!=State::AwaitRetire)return Result::Order;
        if(!validTimeline(observedRetired,producer_)||!(observedRetired.object==slot->data.retired.object)||
           observedRetired.value<slot->data.retired.value)return Result::NotReady;
        *slot=Slot{};return Result::Ok;
    }
};
}  // namespace modavd::frame_inputs
