// SPDX-License-Identifier: Apache-2.0
#include "owned-qa-gfxstream-endpoint.h"
#include <mutex>
#include <cstdio>
#include <cwchar>
namespace modavd::qa {
namespace {
std::mutex guard;
OwnedQaHandle peer,reader,writer;
DWORD peerPid=0;
Nonce challenge{};
bool attached=false,attempted=false;
OwnedQaHandle duplicateLocal(HANDLE h){
 if(!h||h==INVALID_HANDLE_VALUE)throw std::runtime_error("missing inherited QA capability");
 HANDLE local{};if(!DuplicateHandle(GetCurrentProcess(),h,GetCurrentProcess(),&local,0,FALSE,DUPLICATE_SAME_ACCESS))
  throw std::runtime_error("invalid inherited QA capability");
 return OwnedQaHandle(local);
}
}
bool ownedQaTransportBound()noexcept{
 std::lock_guard<std::mutex> lock(guard);return attached&&peer&&GetProcessId(peer.get())==peerPid&&WaitForSingleObject(peer.get(),0)==WAIT_TIMEOUT;
}
bool ownedQaSendAndAwait(OwnedQaFrame&& packet,Ack& ack)noexcept{
 std::lock_guard<std::mutex> lock(guard);
 if(!attached||!peer||GetProcessId(peer.get())!=peerPid||WaitForSingleObject(peer.get(),0)!=WAIT_TIMEOUT)return false;
 const auto id=packet.info.frameId;
 try{
  const auto wire=packOwnedFrame(packet,challenge,peer.get(),peerPid);
  pipeWrite(writer.get(),wire.data(),sizeof(wire));
  pipeRead(reader.get(),ack.data(),sizeof(ack),peer.get(),25000);
  if(ack[0]!=kReceipt||ack[1]!=challenge[0]||ack[2]!=challenge[1]||ack[3]!=peerPid||ack[4]!=id||ack[5]!=0||ack[9]!=id)
   throw std::runtime_error("QA receiver receipt rejected");
  return true;
 }catch(const std::exception& e){fprintf(stderr,"OWNED_QA_ENDPOINT transport failure: %s\n",e.what());attached=false;return false;}
}
static int bind(HANDLE process,DWORD pid,HANDLE in,HANDLE out,uint64_t n0,uint64_t n1){
 std::lock_guard<std::mutex> lock(guard);
 // One-time capability association. No target PID open/search whatsoever.
 if(attempted)return 0;attempted=true;
 try{
  if(!pid||pid==GetCurrentProcessId()||(!n0&&!n1)||GetProcessId(process)!=pid||WaitForSingleObject(process,0)!=WAIT_TIMEOUT)
   throw std::runtime_error("QA exact receiver rejected");
  auto p=duplicateLocal(process),r=duplicateLocal(in),w=duplicateLocal(out);
  if(GetFileType(r.get())!=FILE_TYPE_PIPE||GetFileType(w.get())!=FILE_TYPE_PIPE)throw std::runtime_error("QA private pipe required");
  const Nonce nonce{n0,n1};const Hello hello{kHello,n0,n1,pid};pipeWrite(w.get(),hello.data(),sizeof(hello));
  Hello ack{};pipeRead(r.get(),ack.data(),sizeof(ack),p.get(),10000);
  if(ack!=Hello{kHelloAck,n0,n1,pid})throw std::runtime_error("QA receiver challenge failed");
  peer=std::move(p);reader=std::move(r);writer=std::move(w);peerPid=pid;challenge=nonce;attached=true;
  fprintf(stderr,"OWNED_QA_ENDPOINT bound receiver=%lu\n",pid);return 1;
 }catch(const std::exception&e){fprintf(stderr,"OWNED_QA_ENDPOINT bind rejected: %s\n",e.what());return 0;}
}
}
extern "C" __declspec(dllexport) int gfxstream_owned_qa_bind_transport(
 HANDLE exactReceiverProcess,DWORD expectedReceiverPid,HANDLE pipeFromReceiver,HANDLE pipeToReceiver,uint64_t nonceLo,uint64_t nonceHi){
 return modavd::qa::bind(exactReceiverProcess,expectedReceiverPid,pipeFromReceiver,pipeToReceiver,nonceLo,nonceHi);
}

namespace modavd::qa {
namespace {
bool readHexEnvironment(const wchar_t* name, uint64_t& result) noexcept {
 wchar_t s[17]{};
 const DWORD n=GetEnvironmentVariableW(name,s,17);
 if(n==0||n>16)return false;
 uint64_t v=0;
 for(DWORD i=0;i<n;++i){
  const wchar_t c=s[i];
  unsigned d;
  if(c>=L'0'&&c<=L'9')d=unsigned(c-L'0');
  else if(c>=L'a'&&c<=L'f')d=unsigned(c-L'a')+10;
  else return false;
  v=(v<<4)|d;
 }
 result=v;
 return true;
}
bool validRunTag() noexcept {
 wchar_t t[33]{};
 if(GetEnvironmentVariableW(L"MODAVD_GFXSTREAM_QA_METADATA_RUN",t,33)!=32)return false;
 for(unsigned i=0;i<32;++i)if(!((t[i]>=L'0'&&t[i]<=L'9')||(t[i]>=L'a'&&t[i]<=L'f')))return false;
 return true;
}
bool inherited(HANDLE h) noexcept {
 DWORD flags=0;
 return h&&h!=INVALID_HANDLE_VALUE&&GetHandleInformation(h,&flags)&&(flags&HANDLE_FLAG_INHERIT);
}
bool exactPackagedBackend() noexcept {
 wchar_t exe[32768]{},path[32768]{},expected[32768]{},actual[32768]{};
 DWORD n=GetModuleFileNameW(nullptr,exe,32768);
 if(!n||n>=32768)return false;
 auto* slash=wcsrchr(exe,L'\\');
 if(!slash)return false;
 *slash=0;
 if(swprintf(path,32768,L"%ls\\..\\lib\\qemu\\gfxstream_backend.dll",exe)<0)return false;
 n=GetFullPathNameW(path,32768,expected,nullptr);
 if(!n||n>=32768)return false;
 HMODULE self=nullptr;
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
    reinterpret_cast<LPCWSTR>(&gfxstream_owned_qa_bind_transport),&self))return false;
 n=GetModuleFileNameW(self,actual,32768);
 return n&&n<32768&&!_wcsicmp(actual,expected);
}
}
// Only called from the real stream_renderer_init entrypoint. Zero means no QA
// requested; no locks or capability resolution on the normal renderer path.
int ownedQaBindFromInheritedEnvironment() noexcept {
 wchar_t opt[2]{};
 SetLastError(ERROR_SUCCESS);
 const DWORD n=GetEnvironmentVariableW(L"MODAVD_OWNED_QA_BIND_TRANSPORT",opt,2);
 if(!n&&GetLastError()==ERROR_ENVVAR_NOT_FOUND)return 0;
 if(n!=1||opt[0]!=L'1'||!validRunTag()||!exactPackagedBackend())return -1;
 uint64_t p=0,pid=0,rd=0,wr=0,n0=0,n1=0;
 if(!readHexEnvironment(L"MODAVD_OWNED_QA_RECEIVER_HANDLE",p)||!p||p>UINTPTR_MAX||
    !readHexEnvironment(L"MODAVD_OWNED_QA_RECEIVER_PID",pid)||!pid||pid>UINT32_MAX||
    !readHexEnvironment(L"MODAVD_OWNED_QA_PIPE_FROM_RECEIVER",rd)||!rd||rd>UINTPTR_MAX||
    !readHexEnvironment(L"MODAVD_OWNED_QA_PIPE_TO_RECEIVER",wr)||!wr||wr>UINTPTR_MAX||
    p==rd||p==wr||rd==wr||
    !readHexEnvironment(L"MODAVD_OWNED_QA_NONCE_LO",n0)||
    !readHexEnvironment(L"MODAVD_OWNED_QA_NONCE_HI",n1)||(!n0&&!n1))return -1;
 const auto receiver=reinterpret_cast<HANDLE>(uintptr_t(p));
 const auto from=reinterpret_cast<HANDLE>(uintptr_t(rd));
 const auto to=reinterpret_cast<HANDLE>(uintptr_t(wr));
 DWORD exitCode=0;
 if(!inherited(receiver)||!inherited(from)||!inherited(to)||
    DWORD(pid)==GetCurrentProcessId()||GetProcessId(receiver)!=DWORD(pid)||
    WaitForSingleObject(receiver,0)!=WAIT_TIMEOUT||
    !GetExitCodeProcess(receiver,&exitCode)||exitCode!=STILL_ACTIVE||
    GetFileType(from)!=FILE_TYPE_PIPE||GetFileType(to)!=FILE_TYPE_PIPE)return -1;
 // Endpoint duplicates locally. Close only validated launcher-owned inherited
 // originals, including failure paths. RAII endpoint owns its duplicates.
 const int ok=gfxstream_owned_qa_bind_transport(receiver,DWORD(pid),from,to,n0,n1);
 CloseHandle(receiver);CloseHandle(from);CloseHandle(to);
 if(ok!=1)return -1;
 fprintf(stderr,"ModAVD owned graphics QA receiver bound\n");
 fflush(stderr);
 return 1;
}
void ownedQaCloseTransport() noexcept {
 std::lock_guard<std::mutex> lock(guard);
 attached=false;
 peer=OwnedQaHandle{};reader=OwnedQaHandle{};writer=OwnedQaHandle{};
 peerPid=0;challenge={};
 // attempted deliberately remains true: no unsafe rebind or cross-session reuse.
}
}
