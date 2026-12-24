// SPDX-License-Identifier: Apache-2.0
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <atomic>
#include <thread>
#include <memory>
#include <mutex>
#include <array>
#include "explicit_render_present_service.h"
#include "gfxstream/host/explicit_render_input_export.h"
#include "explicit_render_present_ipc.h"

namespace gfxstream::host::present_input {
namespace ipc=modavd::frame_inputs::ipc;

// Only a trusted QEMU host caller supplies two private pipe handles from
// its own inherited CRT descriptors. No app/guest packet can start this worker.
// All IPC and handle transfers run off render and device locks.
class PresentTransport {
    struct Flight {
        ipc::PresentToken token{};
        std::shared_ptr<const ProductionFrameLease> lease;
        bool acknowledged=false;
    };
    HANDLE read_=nullptr,write_=nullptr,receiver_=nullptr;
    std::atomic<bool> stopping_{false},exited_{false},ready_{false};
    std::thread worker_;
    std::shared_ptr<PresentBroker> broker_;
    std::array<Flight,3> flights_{};
    std::array<uint8_t,ipc::kAckBytes> ackBytes_{};
    DWORD ackAt_=0;
    ipc::ReceiveOrder order_;
    // Send is irreversible once any packet bytes can reach the peer.
    // Keep all published pins until actual retirement, even after EOF.
    // An incomplete transport is bounded to three slots and never reopens.
    static uint64_t instanceId() noexcept {
        using RandomFn=NTSTATUS(WINAPI*)(BCRYPT_ALG_HANDLE,PUCHAR,ULONG,ULONG);
        static HMODULE module=LoadLibraryExW(L"bcrypt.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        static auto random=module?reinterpret_cast<RandomFn>(GetProcAddress(module,"BCryptGenRandom")):nullptr;
        uint64_t n=0;
        if(!random||random(nullptr,reinterpret_cast<PUCHAR>(&n),sizeof(n),
                          BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return 0;
        return n;
    }
    bool writeBytes(const uint8_t* data,DWORD bytes) {
        DWORD at=0;
        while(at<bytes&&!stopping_.load(std::memory_order_acquire)){
            DWORD n=0;
            if(!WriteFile(write_,data+at,bytes-at,&n,nullptr)||!n)return false;
            at+=n;
        }
        return at==bytes;
    }
    bool readHello(std::array<uint8_t,ipc::kHelloBytes>& b) {
        DWORD at=0;
        while(at<b.size()&&!stopping_.load(std::memory_order_acquire)){
            DWORD n=0;
            if(!PeekNamedPipe(read_,nullptr,0,nullptr,&n,nullptr))return false;
            if(!n){Sleep(1);continue;}
            DWORD got=0;
            if(!ReadFile(read_,b.data()+at,(std::min)(n,DWORD(b.size()-at)),&got,nullptr)||!got)return false;
            at+=got;
        }
        return at==b.size();
    }
    bool handshake() {
        const auto pid=GetCurrentProcessId();
        auto hello=ipc::encodeHello({ipc::HelloKind::Engine,pid,0,0});
        ipc::Hello reply;
        if(!writeBytes(hello.data(),DWORD(hello.size()))||!readHello(hello)||
           !ipc::decodeHello(hello.data(),hello.size(),reply)||reply.kind!=ipc::HelloKind::Receiver||
           reply.enginePid!=pid)return false;
        // Only this private authenticated channel may deliver a receiver
        // process handle already duplicated INTO us. PID alone is not auth.
        HANDLE h=reinterpret_cast<HANDLE>(uintptr_t(reply.receiverHandle));
        if(GetProcessId(h)!=reply.receiverPid||WaitForSingleObject(h,0)!=WAIT_TIMEOUT)return false;
        receiver_=h;return true;
    }
    static void cancel(const RendererPresentLease& lease) noexcept {
        // Never published, including broker-expired frames. Exporter queues
        // cancellation only after the actual Vulkan producer-ready fence.
        if(lease.cancelUnpublished) lease.cancelUnpublished();
        else if(lease.pin&&lease.pin->cancelUnpublished) lease.pin->cancelUnpublished();
    }
    bool pumpAcks() {
        for(unsigned i=0;i<3;++i){
            DWORD available=0;
            if(!PeekNamedPipe(read_,nullptr,0,nullptr,&available,nullptr))return false;
            if(!available)return true;
            DWORD got=0;
            if(!ReadFile(read_,ackBytes_.data()+ackAt_,
                         (std::min)(available,DWORD(ackBytes_.size()-ackAt_)),&got,nullptr)||!got)return false;
            ackAt_+=got;
            if(ackAt_!=ackBytes_.size())continue;
            ackAt_=0;ipc::RetireAck ack;
            if(!ipc::decodeAck(ackBytes_.data(),ackBytes_.size(),ack))return false;
            auto found=std::find_if(flights_.begin(),flights_.end(),[&](const auto& f){
                return f.lease&&f.token==ack.token&&!f.acknowledged;
            });
            if(found==flights_.end()||ack.retiredValue!=found->lease->retired.value)return false;
            found->acknowledged=true;
            if(ack.disposition==ipc::Disposition::NeverConsumed){
                if(!found->lease->retireNeverConsumed)return false;
                found->lease->retireNeverConsumed();
            }
        }
        return true;
    }
    void retire() {
        for(auto& f:flights_) if(f.lease&&f.acknowledged&&f.lease->retiredComplete&&
            f.lease->retiredComplete())f={};
    }
    bool publish(MatchedPresent&& m,Flight& slot) {
        auto lease=m.renderer.pin;
        if(!lease||!m.producer.valid()||!lease->keepAlive||!lease->readyComplete||
           !lease->retiredComplete||lease->metadata.epoch!=m.renderer.epoch||
           lease->metadata.frame!=m.renderer.frame||m.producer.adapter!=lease->adapter||
           m.producer.queueFamily!=lease->queueFamily){
            cancel(m.renderer);return true;
        }
        ipc::PresentPacket p;
        const auto& owner=m.producer;
        p.producer={owner.instance,owner.channel,owner.device,owner.generation,owner.adapter,
                    owner.surface,owner.surfaceGeneration,owner.queueFamily};
        p.token={m.renderer.epoch,m.renderer.frame,m.surface.serial};p.metadata=lease->metadata;
        std::array<HANDLE,modavd::frame_inputs::kRoles+2> transferred{};
        unsigned count=0;
        auto duplicate=[&](uint64_t local,uint64_t& dest){
            if(!ipc::validHandle(local))return false;
            HANDLE remote=nullptr;
            if(!DuplicateHandle(GetCurrentProcess(),reinterpret_cast<HANDLE>(uintptr_t(local)),
                    receiver_,&remote,0,FALSE,DUPLICATE_SAME_ACCESS))return false;
            transferred[count++]=remote;dest=reinterpret_cast<uintptr_t>(remote);return true;
        };
        bool ok=WaitForSingleObject(receiver_,0)==WAIT_TIMEOUT;
        for(size_t i=0;i<p.resources.size()&&ok;++i) {
            const auto& r=lease->resources[i];auto& t=p.resources[i];
            t.object=r.object;t.allocation=r.allocation;t.allocationBytes=r.allocationBytes;
            t.width=r.width;t.height=r.height;t.samples=t.mips=t.layers=1;
            t.role=r.role;t.format=r.format;t.layout=r.layout;
            ok=duplicate(r.localHandle,t.receiverHandle);
        }
        if(ok){
            p.ready.object=lease->ready.object;p.ready.value=lease->ready.value;
            p.retired.object=lease->retired.object;p.retired.value=lease->retired.value;
            ok=duplicate(lease->ready.localHandle,p.ready.receiverHandle)&&
               duplicate(lease->retired.localHandle,p.retired.receiverHandle);
        }
        if(!ok||!order_.accept(p)){
            // No bytes sent. Only revoke precisely the handles we just
            // duplicated; after any write, never close a peer handle by ID.
            for(unsigned i=0;i<count;++i){
                HANDLE local=nullptr;
                if(DuplicateHandle(receiver_,transferred[i],GetCurrentProcess(),&local,0,FALSE,
                   DUPLICATE_CLOSE_SOURCE|DUPLICATE_SAME_ACCESS)&&local)CloseHandle(local);
            }
            cancel(m.renderer);return true;
        }
        slot={p.token,std::move(lease),false};
        auto bytes=ipc::encodePresent(p);
        return writeBytes(bytes.data(),DWORD(bytes.size()));
    }
    void run() noexcept {
        struct Exit {PresentTransport* self;~Exit(){
            self->ready_.store(false,std::memory_order_release);
            setProductionPresentTransportReady(false);
            if(self->broker_){
                self->broker_->invalidatePresent();
                while(auto r=self->broker_->takeUnpublishedCancelled())PresentTransport::cancel(*r);
            }
            if(self->read_){CloseHandle(self->read_);self->read_=nullptr;}
            if(self->write_){CloseHandle(self->write_);self->write_=nullptr;}
            if(self->receiver_){CloseHandle(self->receiver_);self->receiver_=nullptr;}
            self->exited_.store(true,std::memory_order_release);
        }} done{this};
        try{
            if(!handshake())return;
            const auto instance=instanceId();if(!instance)return;
            // Broker must exist in the real FrameBuffer/typed exporter path.
            // No renderer is automatically authorized by pipe availability.
            broker_=std::make_shared<PresentBroker>(instance);
            const auto deadline=GetTickCount64()+5000;
            while(!installProductionPresentBroker(broker_)){
                if(stopping_.load(std::memory_order_acquire)||
                   WaitForSingleObject(receiver_,0)!=WAIT_TIMEOUT||GetTickCount64()>=deadline)return;
                Sleep(5);
            }
            setProductionPresentTransportReady(true);ready_.store(true,std::memory_order_release);
            while(!stopping_.load(std::memory_order_acquire)&&
                  WaitForSingleObject(receiver_,0)==WAIT_TIMEOUT){
                if(!pumpAcks())return;
                retire();
                while(auto old=broker_->takeUnpublishedCancelled())cancel(*old);
                auto free=std::find_if(flights_.begin(),flights_.end(),[](auto& f){return !f.lease;});
                if(free!=flights_.end()&&productionPresentReady()){
                    if(auto matched=broker_->takeMatched()) {
                        if(!publish(std::move(*matched),*free))return;
                        continue;
                    }
                }
                Sleep(1);
            }
        }catch(...){/* Preserve every published lease; ordinary RGB remains. */}
    }
public:
    PresentTransport(HANDLE r,HANDLE w):read_(r),write_(w){}
    PresentTransport(const PresentTransport&)=delete;
    PresentTransport& operator=(const PresentTransport&)=delete;
    // This object is process-owned and is never reused after disconnect.
    // If a peer crashes before retirement, its three bounded pins remain
    // until process exit, not destroyed under a potentially live GPU.
    bool start() noexcept {
        try { worker_=std::thread([this]{run();}); return true; }
        catch(...) {return false;}
    }
    bool ready()const noexcept{return ready_.load(std::memory_order_acquire);}
    void stop() noexcept {
        stopping_.store(true,std::memory_order_release);
        if(worker_.joinable()){
            while(!exited_.load(std::memory_order_acquire)){
                CancelSynchronousIo(worker_.native_handle());Sleep(1);
            }
            worker_.join();retire();
        }
        if(receiver_){CloseHandle(receiver_);receiver_=nullptr;}
        if(read_){CloseHandle(read_);read_=nullptr;}
        if(write_){CloseHandle(write_);write_=nullptr;}
    }
};

inline std::mutex& transportMutex(){static auto* m=new std::mutex;return *m;}
inline PresentTransport*& transport(){static PresentTransport* t=nullptr;return t;}
inline int startTransport(uint64_t r,uint64_t w){
    std::lock_guard<std::mutex> l(transportMutex());
    if(transport()||!ipc::validHandle(r)||!ipc::validHandle(w)||r==w)return 0;
    HANDLE read=reinterpret_cast<HANDLE>(uintptr_t(r)),write=reinterpret_cast<HANDLE>(uintptr_t(w));
    if(GetFileType(read)!=FILE_TYPE_PIPE||GetFileType(write)!=FILE_TYPE_PIPE)return 0;
    std::unique_ptr<PresentTransport> candidate;
    try{candidate=std::make_unique<PresentTransport>(read,write);}catch(...){return 0;}
    if(!candidate->start())return 0; // caller still owns handles on failure
    transport()=candidate.release();
    return 1;
}
inline int transportReady(){
    std::lock_guard<std::mutex> l(transportMutex());return transport()&&transport()->ready();
}
inline void stopTransport(){
    std::lock_guard<std::mutex> l(transportMutex());if(transport())transport()->stop();
}
}
#endif
