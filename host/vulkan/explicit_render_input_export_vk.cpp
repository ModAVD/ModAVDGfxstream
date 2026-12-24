// SPDX-License-Identifier: Apache-2.0
#define VK_NO_PROTOTYPES
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "explicit_render_input_export_vk.h"
#include <atomic>
#include <mutex>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <vector>
#include <cstring>
#include <cstdio>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
namespace gfxstream::host {
using namespace modavd::frame_inputs;
namespace {
constexpr VkFormat sourceFormats[]={VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_FORMAT_R32G32_SFLOAT,VK_FORMAT_R8_UNORM,VK_FORMAT_R8_UNORM};
constexpr DXGI_FORMAT dxFormats[]={DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R8_UNORM,DXGI_FORMAT_R8_UNORM};
constexpr VkImageUsageFlags sharedUsage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr VkFormat shareFormat(unsigned j){return j==1?VK_FORMAT_R32_SFLOAT:sourceFormats[j];}
void vkcheck(VkResult r,const char*n){if(r!=VK_SUCCESS){fprintf(stderr,"Explicit render input %s VkResult=%d\n",n,int(r));throw std::runtime_error(n);}}
void dxcheck(HRESULT r,const char*n){if(FAILED(r)){fprintf(stderr,"Explicit render input %s HRESULT=%08lx\n",n,(unsigned long)r);throw std::runtime_error(n);}}
bool equal(LUID a,LUID b){return a.HighPart==b.HighPart&&a.LowPart==b.LowPart;}
#define INST(X) X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceImageFormatProperties2) X(vkGetPhysicalDeviceExternalSemaphoreProperties) X(vkGetDeviceProcAddr)
#define DEVICE(X) X(vkGetMemoryWin32HandlePropertiesKHR) X(vkImportSemaphoreWin32HandleKHR) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCmdCopyImageToBuffer) X(vkCmdCopyBufferToImage) X(vkQueueSubmit) X(vkGetFenceStatus) X(vkWaitForFences) X(vkCreateFence) X(vkDestroyFence) X(vkGetSemaphoreCounterValue)
struct Api {
#define DECL(name) PFN_##name name{};
 INST(DECL) DEVICE(DECL)
#undef DECL
 void load(const RenderInputCopyContext& c){
#define LOAD(name) name=reinterpret_cast<PFN_##name>(c.getInstanceProcAddr(c.instance,#name));if(!name)throw std::runtime_error(#name);
 INST(LOAD)
#undef LOAD
#define LOAD(name) name=reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(c.device,#name));if(!name)throw std::runtime_error(#name);
 DEVICE(LOAD)
#undef LOAD
 }
};
struct LocalHandle { HANDLE h{}; ~LocalHandle(){if(h)CloseHandle(h);} LocalHandle()=default; LocalHandle(const LocalHandle&)=delete; LocalHandle& operator=(const LocalHandle&)=delete; };
struct Imported{VkImage image{};VkDeviceMemory memory{};};
}
class RenderInputExportSession {
public:
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Fence> ready,retired;
    std::array<LocalHandle,2> handles;
    ObjectId readyId{},retiredId{};
    uint64_t nextValue=1;
    std::atomic<uint64_t> cancelled{0};
    std::mutex retirementMutex;

    void certifyNoUse(uint64_t value) noexcept {
        auto current=cancelled.load(std::memory_order_relaxed);
        while(current<value&&!cancelled.compare_exchange_weak(current,value,
                  std::memory_order_release,std::memory_order_relaxed)){}
    }

    bool tryRetire(uint64_t value) noexcept {
        std::lock_guard<std::mutex> lock(retirementMutex);
        const auto consumed=retired->GetCompletedValue();
        if(consumed==UINT64_MAX)return false;
        if(consumed>=value)return true;
        if(cancelled.load(std::memory_order_acquire)!=value)return false;
        const auto produced=ready->GetCompletedValue();
        if(produced==UINT64_MAX||produced<value)return false;
        // No receiver used this lease. The real GPU copy has completed.
        if(FAILED(retired->Signal(value)))return false;
        const auto actual=retired->GetCompletedValue();
        return actual!=UINT64_MAX&&actual>=value;
    }
    VkDevice sourceDevice{};
    uint64_t boxedDevice=0;
};
struct ExportPin {
    std::shared_ptr<RenderInputExportSession> session;
    std::array<ComPtr<ID3D12Resource>,5> images;
    std::array<LocalHandle,5> handles;
};
static std::atomic<uint64_t> nextId{1};
static ObjectId makeId() {
    auto n=nextId.load(std::memory_order_relaxed);
    do {
        if(!n||n==UINT64_MAX)throw std::runtime_error("resource identity exhausted");
    } while(!nextId.compare_exchange_weak(n,n+1,std::memory_order_relaxed));
    return {n,1};
}
struct Copy final : RenderInputCopy {
 RenderInputCopyContext ctx{}; Api a; VkPhysicalDeviceMemoryProperties mem{}; LUID luid{};
 std::shared_ptr<ExportPin> pin=std::make_shared<ExportPin>();
 std::shared_ptr<ProductionFrameLease> frame=std::make_shared<ProductionFrameLease>();
 std::shared_ptr<const void> sourcePin;
 std::array<Imported,5> images;
 VkSemaphore readySem{}; VkFence finished{}; VkCommandPool pool{}; VkCommandBuffer cmd{};
 VkBuffer depthBuffer{}; VkDeviceMemory depthMem{};
 bool submitted=false;
 void validateContext(const RenderInputCopyContext& c){
  if(!c.instance||!c.physical||!c.device||!c.queue||c.family==VK_QUEUE_FAMILY_IGNORED||!c.getInstanceProcAddr||
     !c.memoryWin32||!c.semaphoreWin32||!c.timeline)throw std::runtime_error("actual host Vulkan device/Win32 extension enablement required");
  ctx=c;a.load(ctx);
  VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};VkPhysicalDeviceProperties2 pp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};pp.pNext=&id;a.vkGetPhysicalDeviceProperties2(ctx.physical,&pp);
  if(!id.deviceLUIDValid||id.deviceNodeMask!=1||pp.properties.vendorID!=0x10de)throw std::runtime_error("single-node NVIDIA LUID required");
  std::memcpy(&luid,id.deviceLUID,VK_LUID_SIZE);
  uint32_t count=0;a.vkGetPhysicalDeviceQueueFamilyProperties(ctx.physical,&count,nullptr);std::vector<VkQueueFamilyProperties> families(count);a.vkGetPhysicalDeviceQueueFamilyProperties(ctx.physical,&count,families.data());
  if(ctx.family>=count||!families[ctx.family].queueCount||!(families[ctx.family].queueFlags&VK_QUEUE_GRAPHICS_BIT))throw std::runtime_error("graphics queue family mismatch");
  a.vkGetPhysicalDeviceMemoryProperties(ctx.physical,&mem);
  for(unsigned j=0;j<5;j++){
   VkPhysicalDeviceExternalImageFormatInfo ext{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};ext.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
   VkPhysicalDeviceImageFormatInfo2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};query.pNext=&ext;query.format=shareFormat(j);query.type=VK_IMAGE_TYPE_2D;query.tiling=VK_IMAGE_TILING_OPTIMAL;query.usage=sharedUsage;
   VkExternalImageFormatProperties external{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};VkImageFormatProperties2 out{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};out.pNext=&external;
   const auto status=a.vkGetPhysicalDeviceImageFormatProperties2(ctx.physical,&query,&out);const auto caps=external.externalMemoryProperties;
   if(status!=VK_SUCCESS||!(caps.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)||!(caps.compatibleHandleTypes&VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT))throw std::runtime_error("D3D12_RESOURCE import unsupported on host physical device");
  }
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};type.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE;
  VkPhysicalDeviceExternalSemaphoreInfo sem{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};sem.pNext=&type;sem.handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
  VkExternalSemaphoreProperties sp{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};a.vkGetPhysicalDeviceExternalSemaphoreProperties(ctx.physical,&sem,&sp);
  if(!(sp.externalSemaphoreFeatures&VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT)||!(sp.compatibleHandleTypes&VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT))throw std::runtime_error("D3D12_FENCE semaphore import unsupported on actual host device");
 }
 uint32_t memoryType(uint32_t bits){for(unsigned i=0;i<mem.memoryTypeCount;i++)if((bits&(1u<<i))&&(mem.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))return i;throw std::runtime_error("no compatible device-local memory type");}
 void share(ID3D12DeviceChild* object, LocalHandle& h) {
    dxcheck(pin->session->device->CreateSharedHandle(object,nullptr,GENERIC_ALL,nullptr,&h.h),"create shared resource handle");
 }
 void openD3d(){
  // Match the host VkPhysicalDevice's exact LUID, not its vendor alone.
  static HMODULE dxgi=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32),d3d=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
  if(!dxgi||!d3d)throw std::runtime_error("System D3D12 unavailable");
  auto factoryFn=reinterpret_cast<decltype(&CreateDXGIFactory2)>(GetProcAddress(dxgi,"CreateDXGIFactory2"));
  auto deviceFn=reinterpret_cast<decltype(&D3D12CreateDevice)>(GetProcAddress(d3d,"D3D12CreateDevice"));
  if(!factoryFn||!deviceFn)throw std::runtime_error("System D3D12 exports");
  ComPtr<IDXGIFactory6> f;dxcheck(factoryFn(0,IID_PPV_ARGS(&f)),"DXGI factory");ComPtr<IDXGIAdapter1> adapter;
  for(unsigned i=0;;i++){ComPtr<IDXGIAdapter1> x;auto hr=f->EnumAdapters1(i,&x);if(hr==DXGI_ERROR_NOT_FOUND)break;dxcheck(hr,"enumerate adapter");DXGI_ADAPTER_DESC1 d{};dxcheck(x->GetDesc1(&d),"DXGI adapter desc");if(equal(d.AdapterLuid,luid)&&!(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)){adapter=x;break;}}
  if(!adapter)throw std::runtime_error("DXGI and actual host Vulkan LUID mismatch");
  dxcheck(deviceFn(adapter.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&pin->session->device)),"D3D12 resource owner");
  if(!equal(pin->session->device->GetAdapterLuid(),luid)||pin->session->device->GetNodeCount()!=1)throw std::runtime_error("allocation device mismatch");
  dxcheck(pin->session->device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&pin->session->ready)),"ready fence");
  dxcheck(pin->session->device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&pin->session->retired)),"retired fence");
 }
 void importReady() {

    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};type.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};ci.pNext=&type;
    vkcheck(a.vkCreateSemaphore(ctx.device,&ci,nullptr,&readySem),"create ready timeline");
    VkImportSemaphoreWin32HandleInfoKHR im{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
    im.semaphore=readySem;im.handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;im.handle=pin->session->handles[0].h;
    vkcheck(a.vkImportSemaphoreWin32HandleKHR(ctx.device,&im),"import ready timeline");
 }
 void shareImage(Imported& im,unsigned role,uint32_t width,uint32_t height){
  D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;d.DepthOrArraySize=1;d.MipLevels=1;d.Format=dxFormats[role];d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  dxcheck(pin->session->device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&pin->images[role])),"allocate shared D3D12 RESOURCE");
  share(pin->images[role].Get(),pin->handles[role]);
  auto& h=pin->handles[role];
  const auto ai=pin->session->device->GetResourceAllocationInfo(1,1,&d);
  if(!ai.SizeInBytes||ai.SizeInBytes==UINT64_MAX)throw std::runtime_error("invalid allocation size");
  constexpr Format fs[]={Format::Rgba8Unorm,Format::R32Float,Format::Rg32Float,Format::R8Unorm,Format::R8Unorm};
  frame->resources[role]={makeId(),makeId(),ai.SizeInBytes,width,height,Role(role),fs[role],Layout::ShaderRead,uint64_t(reinterpret_cast<uintptr_t>(h.h))};
  VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};ext.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.pNext=&ext;ci.imageType=VK_IMAGE_TYPE_2D;ci.format=shareFormat(role);ci.extent={width,height,1};ci.mipLevels=1;ci.arrayLayers=1;ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=sharedUsage;ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;ci.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  vkcheck(a.vkCreateImage(ctx.device,&ci,nullptr,&im.image),"create external image");
  VkMemoryRequirements req{};a.vkGetImageMemoryRequirements(ctx.device,im.image,&req);
  VkMemoryWin32HandlePropertiesKHR props{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};vkcheck(a.vkGetMemoryWin32HandlePropertiesKHR(ctx.device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT,h.h,&props),"D3D12_RESOURCE memory props");
  VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};dedicated.image=im.image;
  VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};import.pNext=&dedicated;import.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;import.handle=h.h;
  VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ma.pNext=&import;ma.allocationSize=req.size;ma.memoryTypeIndex=memoryType(req.memoryTypeBits&props.memoryTypeBits);
  vkcheck(a.vkAllocateMemory(ctx.device,&ma,nullptr,&im.memory),"import dedicated D3D12_RESOURCE");vkcheck(a.vkBindImageMemory(ctx.device,im.image,im.memory,0),"bind external image");
 }
 void imageBarrier(VkCommandBuffer cmd,VkImage im,VkImageAspectFlags aspect,VkImageLayout from,VkImageLayout to,VkAccessFlags srcAccess,VkAccessFlags dstAccess,VkPipelineStageFlags stagesSrc,VkPipelineStageFlags stagesDst,uint32_t srcFamily=VK_QUEUE_FAMILY_IGNORED,uint32_t dstFamily=VK_QUEUE_FAMILY_IGNORED){
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.srcAccessMask=srcAccess;b.dstAccessMask=dstAccess;b.oldLayout=from;b.newLayout=to;b.srcQueueFamilyIndex=srcFamily;b.dstQueueFamilyIndex=dstFamily;b.image=im;b.subresourceRange={aspect,0,1,0,1};
  a.vkCmdPipelineBarrier(cmd,stagesSrc,stagesDst,0,0,nullptr,0,nullptr,1,&b);
 }
 void prepare(const RenderInputCopyContext& c,const RenderInputCopySource& f,std::shared_ptr<RenderInputExportSession>& session) {
    if(!validMetadata(f.metadata)||!f.sourcePin||!f.ready||!f.retired||
       f.ready==f.retired||!f.readyValue||!f.retiredValue||
       !f.boxedDevice||!f.boxedQueue||!f.boxedPresentImage)
        throw std::runtime_error("unvalidated source");
    for(unsigned j=0;j<5;j++) {
        const auto& i=f.images[j];
        if(!i.image || (i.format!=sourceFormats[j]&&!(j==1&&i.format==VK_FORMAT_R32_SFLOAT)) ||
           i.layout!=(j==1&&i.format==VK_FORMAT_D32_SFLOAT?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
            throw std::runtime_error("invalid source attachment");
        for(unsigned k=0;k<j;k++)if(i.image==f.images[k].image)throw std::runtime_error("duplicate source attachment");
    }
    // Keep source registry pin through the last GPU access, independently of lease publication.
    sourcePin=f.sourcePin;validateContext(c);
    uint64_t ready=0,retired=0;
    vkcheck(a.vkGetSemaphoreCounterValue(ctx.device,f.ready,&ready),"producer timeline");
    vkcheck(a.vkGetSemaphoreCounterValue(ctx.device,f.retired,&retired),"producer retirement timeline");
    // The decoder proved a preceding, actual signal submission on this exact
    // queue. Do not require CPU-observed GPU completion before queuing the
    // dependent copy: the Vulkan timeline wait establishes visibility.
    if(ready>f.readyValue||retired>=f.retiredValue)throw std::runtime_error("producer timeline not eligible");
    if(!session) {
        pin->session=std::make_shared<RenderInputExportSession>();
        openD3d();
        share(pin->session->ready.Get(),pin->session->handles[0]);
        share(pin->session->retired.Get(),pin->session->handles[1]);
        pin->session->readyId=makeId();pin->session->retiredId=makeId();
        pin->session->sourceDevice=c.device;pin->session->boxedDevice=f.boxedDevice;
        session=pin->session;
    } else {
        pin->session=session;
        if(session->sourceDevice!=c.device||session->boxedDevice!=f.boxedDevice||
            !equal(session->device->GetAdapterLuid(),luid))
            throw std::runtime_error("producer generation changed");
    }
    // One outstanding remote lease at a time; no unbounded GPU resource queue.
    const auto last=session->nextValue-1;
    if((last&&!session->tryRetire(last))||session->nextValue==UINT64_MAX)
        throw std::runtime_error("previous lease not retired");
    importReady();
    frame->metadata=f.metadata;
    static_assert(sizeof(luid)==sizeof(frame->adapter));
    std::memcpy(&frame->adapter,&luid,sizeof(luid));
    frame->boxedDevice=f.boxedDevice;frame->boxedQueue=f.boxedQueue;frame->boxedPresentImage=f.boxedPresentImage;frame->queueFamily=ctx.family;
    frame->ready={session->readyId,session->nextValue,uint64_t(reinterpret_cast<uintptr_t>(pin->session->handles[0].h))};
    frame->retired={session->retiredId,session->nextValue,uint64_t(reinterpret_cast<uintptr_t>(pin->session->handles[1].h))};
    frame->keepAlive=pin;
    frame->readyComplete=[session,value=session->nextValue]() noexcept {
        const auto actual=session->ready->GetCompletedValue();return actual!=UINT64_MAX&&actual>=value;
    };
    frame->retiredComplete=[session,value=session->nextValue]() noexcept {
        return session->tryRetire(value);
    };
    frame->cancelUnpublished=[session,value=session->nextValue]() noexcept {
        session->certifyNoUse(value);
    };
    frame->retireNeverConsumed=[session,value=session->nextValue]() noexcept {
        session->certifyNoUse(value);
    };
    const auto width=f.metadata.renderWidth,height=f.metadata.renderHeight;
    for(unsigned j=0;j<5;j++)shareImage(images[j],j,width,height);
    if(f.images[1].format==VK_FORMAT_D32_SFLOAT){
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=uint64_t(width)*height*4;bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        vkcheck(a.vkCreateBuffer(ctx.device,&bi,nullptr,&depthBuffer),"depth transfer buffer");
        VkMemoryRequirements br{};a.vkGetBufferMemoryRequirements(ctx.device,depthBuffer,&br);
        VkMemoryAllocateInfo ba{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ba.allocationSize=br.size;ba.memoryTypeIndex=memoryType(br.memoryTypeBits);
        vkcheck(a.vkAllocateMemory(ctx.device,&ba,nullptr,&depthMem),"depth transfer memory");
        vkcheck(a.vkBindBufferMemory(ctx.device,depthBuffer,depthMem,0),"bind depth transfer");
    }
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pc.queueFamilyIndex=ctx.family;
    vkcheck(a.vkCreateCommandPool(ctx.device,&pc,nullptr,&pool),"copy pool");
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=pool;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;
    vkcheck(a.vkAllocateCommandBuffers(ctx.device,&ca,&cmd),"copy command buffer");
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkcheck(a.vkBeginCommandBuffer(cmd,&bi),"begin copy");
  for(unsigned j=0;j<5;j++){
   const auto& src=f.images[j];auto& dst=images[j];
   const auto aspect=VkImageAspectFlags(j==1&&src.format==VK_FORMAT_D32_SFLOAT?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT);
   // Source completed on this exact queue/family. Preserve the producer's
   // original shader/depth read layout for subsequent owned fixture use.
   imageBarrier(cmd,src.image,aspect,src.layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
   imageBarrier(cmd,dst.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
   if(j==1&&src.format==VK_FORMAT_D32_SFLOAT){
    // Vulkan D32 depth aspect -> device-local transfer buffer -> R32 float
    // color aspect: exact bits, not a prohibited depth/color image copy.
    VkBufferImageCopy b{};b.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};b.imageExtent={width,height,1};
    a.vkCmdCopyImageToBuffer(cmd,src.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,depthBuffer,1,&b);
    VkBufferMemoryBarrier memBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};memBarrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;memBarrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;memBarrier.srcQueueFamilyIndex=memBarrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;memBarrier.buffer=depthBuffer;memBarrier.size=VK_WHOLE_SIZE;
    a.vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&memBarrier,0,nullptr);
    b.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;a.vkCmdCopyBufferToImage(cmd,depthBuffer,dst.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&b);
   }else{
    VkImageCopy b{};b.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};b.dstSubresource=b.srcSubresource;b.extent={width,height,1};
    a.vkCmdCopyImage(cmd,src.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&b);
   }
   imageBarrier(cmd,src.image,aspect,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,src.layout,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
   imageBarrier(cmd,dst.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,
    VK_ACCESS_TRANSFER_WRITE_BIT,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,ctx.family,VK_QUEUE_FAMILY_EXTERNAL);
  }
  vkcheck(a.vkEndCommandBuffer(cmd),"copy command close");
    VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkcheck(a.vkCreateFence(ctx.device,&fc,nullptr,&finished),"copy completion fence");
    VkTimelineSemaphoreSubmitInfo ti{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    const VkSemaphore signals[]={f.retired,readySem};
    const uint64_t values[]={f.retiredValue,frame->ready.value};
    ti.waitSemaphoreValueCount=1;ti.pWaitSemaphoreValues=&f.readyValue;
    ti.signalSemaphoreValueCount=2;ti.pSignalSemaphoreValues=values;
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};sub.pNext=&ti;
    sub.waitSemaphoreCount=1;sub.pWaitSemaphores=&f.ready;sub.pWaitDstStageMask=&stage;
    sub.commandBufferCount=1;sub.pCommandBuffers=&cmd;
    sub.signalSemaphoreCount=2;sub.pSignalSemaphores=signals;
    vkcheck(a.vkQueueSubmit(ctx.queue,1,&sub,finished),"submit explicit GPU copy");
    submitted=true;
    ++session->nextValue;
 }
 bool complete()const noexcept override {
    return submitted&&a.vkGetFenceStatus(ctx.device,finished)==VK_SUCCESS;
 }
 std::shared_ptr<const ProductionFrameLease> lease()const noexcept override {
    return submitted?frame:nullptr;
 }
 ~Copy() override {
    // Owner retains this object through completion. As a safety net, never
    // destroy live native resources or release source pins on an early drop.
    if(submitted&&!complete()) {
        // Caller must drain this copy before releasing the object. A device
        // loss is terminal for its GPU operations.
        (void)a.vkWaitForFences(ctx.device,1,&finished,VK_TRUE,UINT64_MAX);
    }
    if(!ctx.device)return;
    if(pool)a.vkDestroyCommandPool(ctx.device,pool,nullptr);
    if(readySem)a.vkDestroySemaphore(ctx.device,readySem,nullptr);
    if(finished)a.vkDestroyFence(ctx.device,finished,nullptr);
    for(auto& i:images){if(i.image)a.vkDestroyImage(ctx.device,i.image,nullptr);if(i.memory)a.vkFreeMemory(ctx.device,i.memory,nullptr);}
    if(depthBuffer)a.vkDestroyBuffer(ctx.device,depthBuffer,nullptr);
    if(depthMem)a.vkFreeMemory(ctx.device,depthMem,nullptr);
 }
};
std::unique_ptr<RenderInputCopy> submitRenderInputCopy(const RenderInputCopyContext& c,const RenderInputCopySource& f,std::shared_ptr<RenderInputExportSession>& session) noexcept {
    try {auto result=std::make_unique<Copy>(); result->prepare(c,f,session);return result;}
    catch(...) {return nullptr;}
}
}
