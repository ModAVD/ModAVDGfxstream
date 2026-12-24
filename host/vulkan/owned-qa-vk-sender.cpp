// SPDX-License-Identifier: Apache-2.0
#define VK_NO_PROTOTYPES
#include "owned-qa-vk-sender.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <vector>
#include <cstring>
#include <cstdio>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
namespace modavd::qa {
namespace {
constexpr VkFormat sourceFormats[]={VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_FORMAT_R32G32_SFLOAT,VK_FORMAT_R8_UNORM,VK_FORMAT_R8_UNORM};
constexpr DXGI_FORMAT dxFormats[]={DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R8_UNORM,DXGI_FORMAT_R8_UNORM};
constexpr VkImageUsageFlags sharedUsage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr VkFormat shareFormat(unsigned j){return j==1?VK_FORMAT_R32_SFLOAT:sourceFormats[j];}
void vkcheck(VkResult r,const char*n){if(r!=VK_SUCCESS){fprintf(stderr,"OWNED_QA_VK %s VkResult=%d\n",n,int(r));throw std::runtime_error(n);}}
void dxcheck(HRESULT r,const char*n){if(FAILED(r)){fprintf(stderr,"OWNED_QA_VK %s HRESULT=%08lx\n",n,(unsigned long)r);throw std::runtime_error(n);}}
bool equal(LUID a,LUID b){return a.HighPart==b.HighPart&&a.LowPart==b.LowPart;}
#define INST(X) X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceImageFormatProperties2) X(vkGetPhysicalDeviceExternalSemaphoreProperties) X(vkGetDeviceProcAddr)
#define DEVICE(X) X(vkGetMemoryWin32HandlePropertiesKHR) X(vkImportSemaphoreWin32HandleKHR) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCmdCopyImageToBuffer) X(vkCmdCopyBufferToImage) X(vkQueueSubmit) X(vkGetFenceStatus)
struct Api {
#define DECL(name) PFN_##name name{};
 INST(DECL) DEVICE(DECL)
#undef DECL
 void load(const OwnedQaHostVkContext& c){
#define LOAD(name) name=reinterpret_cast<PFN_##name>(c.getInstanceProcAddr(c.instance,#name));if(!name)throw std::runtime_error(#name);
 INST(LOAD)
#undef LOAD
#define LOAD(name) name=reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(c.device,#name));if(!name)throw std::runtime_error(#name);
 DEVICE(LOAD)
#undef LOAD
 }
};
struct Imported{VkImage image{};VkDeviceMemory memory{};ComPtr<ID3D12Resource> dx;};
}
struct OwnedQaVkSender::Impl {
 OwnedQaHostVkContext ctx{};Api a;VkPhysicalDeviceMemoryProperties mem{};LUID luid{};
 ComPtr<ID3D12Device> allocationDevice;ComPtr<ID3D12Fence> readyFence,retiredFence;
 VkSemaphore readySem{},retiredSem{};VkCommandPool pool{};HANDLE readyEvent=nullptr;uint64_t lastSubmitted=0;bool queueFailure=false;
 struct Slot{
  std::array<Imported,5> image;VkCommandBuffer cmd{};VkBuffer depthBuffer{};VkDeviceMemory depthMem{};
  OwnedQaFrameInfo info{};uint64_t id=0;bool published=false;
 };
 std::array<Slot,2> slots;
 void validateContext(const OwnedQaHostVkContext& c){
  if(!c.instance||!c.physical||!c.device||!c.queue||c.family==VK_QUEUE_FAMILY_IGNORED||!c.getInstanceProcAddr||
     !c.externalMemoryWin32Enabled||!c.externalSemaphoreWin32Enabled)throw std::runtime_error("QA actual host Vulkan device/Win32 extension enablement required");
  ctx=c;a.load(ctx);
  VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};VkPhysicalDeviceProperties2 pp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};pp.pNext=&id;a.vkGetPhysicalDeviceProperties2(ctx.physical,&pp);
  if(!id.deviceLUIDValid||id.deviceNodeMask!=1||pp.properties.vendorID!=0x10de)throw std::runtime_error("QA expected single-node NVIDIA LUID");
  std::memcpy(&luid,id.deviceLUID,VK_LUID_SIZE);
  uint32_t count=0;a.vkGetPhysicalDeviceQueueFamilyProperties(ctx.physical,&count,nullptr);std::vector<VkQueueFamilyProperties> families(count);a.vkGetPhysicalDeviceQueueFamilyProperties(ctx.physical,&count,families.data());
  if(ctx.family>=count||!families[ctx.family].queueCount||!(families[ctx.family].queueFlags&VK_QUEUE_GRAPHICS_BIT))throw std::runtime_error("QA graphics queue family mismatch");
  a.vkGetPhysicalDeviceMemoryProperties(ctx.physical,&mem);
  for(unsigned j=0;j<5;j++){
   VkPhysicalDeviceExternalImageFormatInfo ext{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};ext.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
   VkPhysicalDeviceImageFormatInfo2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};query.pNext=&ext;query.format=shareFormat(j);query.type=VK_IMAGE_TYPE_2D;query.tiling=VK_IMAGE_TILING_OPTIMAL;query.usage=sharedUsage;
   VkExternalImageFormatProperties external{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};VkImageFormatProperties2 out{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};out.pNext=&external;
   const auto status=a.vkGetPhysicalDeviceImageFormatProperties2(ctx.physical,&query,&out);const auto caps=external.externalMemoryProperties;
   if(status!=VK_SUCCESS||!(caps.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)||!(caps.compatibleHandleTypes&VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT))throw std::runtime_error("QA D3D12_RESOURCE import unsupported on host physical device");
  }
  VkPhysicalDeviceExternalSemaphoreInfo sem{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};sem.handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
  VkExternalSemaphoreProperties sp{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};a.vkGetPhysicalDeviceExternalSemaphoreProperties(ctx.physical,&sem,&sp);
  if(!(sp.externalSemaphoreFeatures&VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT)||!(sp.compatibleHandleTypes&VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT))throw std::runtime_error("QA D3D12_FENCE semaphore import unsupported on actual host device");
 }
 uint32_t memoryType(uint32_t bits){for(unsigned i=0;i<mem.memoryTypeCount;i++)if((bits&(1u<<i))&&(mem.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))return i;throw std::runtime_error("QA no compatible device-local memory type");}
 OwnedQaHandle share(ID3D12DeviceChild* r){HANDLE h{};dxcheck(allocationDevice->CreateSharedHandle(r,nullptr,GENERIC_ALL,nullptr,&h),"create owned resource handle");return OwnedQaHandle(h);}
 void openD3d(){
  // Match the host VkPhysicalDevice's exact LUID, not its vendor alone.
  static HMODULE dxgi=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32),d3d=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
  if(!dxgi||!d3d)throw std::runtime_error("System D3D12 unavailable");
  auto factoryFn=reinterpret_cast<decltype(&CreateDXGIFactory2)>(GetProcAddress(dxgi,"CreateDXGIFactory2"));
  auto deviceFn=reinterpret_cast<decltype(&D3D12CreateDevice)>(GetProcAddress(d3d,"D3D12CreateDevice"));
  if(!factoryFn||!deviceFn)throw std::runtime_error("System D3D12 exports");
  ComPtr<IDXGIFactory6> f;dxcheck(factoryFn(0,IID_PPV_ARGS(&f)),"DXGI factory");ComPtr<IDXGIAdapter1> adapter;
  for(unsigned i=0;;i++){ComPtr<IDXGIAdapter1> x;if(f->EnumAdapters1(i,&x)==DXGI_ERROR_NOT_FOUND)break;DXGI_ADAPTER_DESC1 d{};dxcheck(x->GetDesc1(&d),"DXGI adapter desc");if(equal(d.AdapterLuid,luid)&&!(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)){adapter=x;break;}}
  if(!adapter)throw std::runtime_error("QA DXGI and actual host Vulkan LUID mismatch");
  dxcheck(deviceFn(adapter.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&allocationDevice)),"QA D3D12 resource owner");
  if(!equal(allocationDevice->GetAdapterLuid(),luid)||allocationDevice->GetNodeCount()!=1)throw std::runtime_error("QA allocation device mismatch");
  dxcheck(allocationDevice->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&readyFence)),"ready fence");
  dxcheck(allocationDevice->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&retiredFence)),"retired fence");
 }
 void importFence(ID3D12Fence* f,VkSemaphore& sem){
  auto h=share(f);VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};vkcheck(a.vkCreateSemaphore(ctx.device,&ci,nullptr,&sem),"create D3D12-backed Vulkan semaphore");
  VkImportSemaphoreWin32HandleInfoKHR im{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};im.semaphore=sem;im.handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;im.handle=h.get();
  vkcheck(a.vkImportSemaphoreWin32HandleKHR(ctx.device,&im),"import D3D12 fence");
 }
 void shareImage(Imported& im,unsigned role){
  D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=320;d.Height=180;d.DepthOrArraySize=1;d.MipLevels=1;d.Format=dxFormats[role];d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
  D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
  dxcheck(allocationDevice->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&im.dx)),"allocate shared D3D12 RESOURCE");
  auto h=share(im.dx.Get());
  VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};ext.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.pNext=&ext;ci.imageType=VK_IMAGE_TYPE_2D;ci.format=shareFormat(role);ci.extent={320,180,1};ci.mipLevels=1;ci.arrayLayers=1;ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=sharedUsage;ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;ci.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  vkcheck(a.vkCreateImage(ctx.device,&ci,nullptr,&im.image),"create external image");
  VkMemoryRequirements req{};a.vkGetImageMemoryRequirements(ctx.device,im.image,&req);
  VkMemoryWin32HandlePropertiesKHR props{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};vkcheck(a.vkGetMemoryWin32HandlePropertiesKHR(ctx.device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT,h.get(),&props),"D3D12_RESOURCE memory props");
  VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};dedicated.image=im.image;
  VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};import.pNext=&dedicated;import.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;import.handle=h.get();
  VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ma.pNext=&import;ma.allocationSize=req.size;ma.memoryTypeIndex=memoryType(req.memoryTypeBits&props.memoryTypeBits);
  vkcheck(a.vkAllocateMemory(ctx.device,&ma,nullptr,&im.memory),"import dedicated D3D12_RESOURCE");vkcheck(a.vkBindImageMemory(ctx.device,im.image,im.memory,0),"bind external image");
 }
 void open(const OwnedQaHostVkContext& c){
  validateContext(c);openD3d();readyEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!readyEvent)throw std::runtime_error("QA completion event");importFence(readyFence.Get(),readySem);importFence(retiredFence.Get(),retiredSem);
  VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pc.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;pc.queueFamilyIndex=ctx.family;
  vkcheck(a.vkCreateCommandPool(ctx.device,&pc,nullptr,&pool),"QA copy command pool");
  for(auto& s:slots){
   VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=pool;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;vkcheck(a.vkAllocateCommandBuffers(ctx.device,&ca,&s.cmd),"QA copy command buffer");
   for(unsigned j=0;j<5;j++)shareImage(s.image[j],j);
   VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};buffer.size=320*180*4;buffer.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;buffer.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
   vkcheck(a.vkCreateBuffer(ctx.device,&buffer,nullptr,&s.depthBuffer),"device-local depth transfer buffer");VkMemoryRequirements br{};a.vkGetBufferMemoryRequirements(ctx.device,s.depthBuffer,&br);
   VkMemoryAllocateInfo ba{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ba.allocationSize=br.size;ba.memoryTypeIndex=memoryType(br.memoryTypeBits);vkcheck(a.vkAllocateMemory(ctx.device,&ba,nullptr,&s.depthMem),"depth buffer allocation");vkcheck(a.vkBindBufferMemory(ctx.device,s.depthBuffer,s.depthMem,0),"depth buffer bind");
  }
  fprintf(stderr,"OWNED_QA_VK_SENDER initialized same_luid=%08x:%08x roles=5 slots=2 D3D12_OWNER=1 dedicated_import=1 fence_import=2\n",unsigned(luid.HighPart),unsigned(luid.LowPart));
 }
 bool validate(const OwnedQaVkFrame& f)const{
  if(!validateOwnedQaSenderFrameInfo(f.info)||!equal(f.info.adapter,luid)||f.info.frameId!=lastSubmitted+1||f.device!=ctx.device||f.queue!=ctx.queue||!f.sourceComplete)return false;
  for(unsigned j=0;j<5;j++){const auto& src=f.images[j];
   const VkImageUsageFlags require=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|(j==1?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
   if(src.role!=OwnedQaRole(j)||!src.image||src.format!=sourceFormats[j]||src.extent.width!=320||src.extent.height!=180||src.family!=ctx.family||
      src.layout!=(j==1?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)||(src.usage&require)!=require||(src.usage&VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT))return false;
   for(unsigned k=0;k<j;k++)if(src.image==f.images[k].image)return false;
  }
  return true;
 }
 void imageBarrier(VkCommandBuffer cmd,VkImage im,VkImageAspectFlags aspect,VkImageLayout from,VkImageLayout to,VkAccessFlags srcAccess,VkAccessFlags dstAccess,VkPipelineStageFlags stagesSrc,VkPipelineStageFlags stagesDst,uint32_t srcFamily=VK_QUEUE_FAMILY_IGNORED,uint32_t dstFamily=VK_QUEUE_FAMILY_IGNORED){
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.srcAccessMask=srcAccess;b.dstAccessMask=dstAccess;b.oldLayout=from;b.newLayout=to;b.srcQueueFamilyIndex=srcFamily;b.dstQueueFamilyIndex=dstFamily;b.image=im;b.subresourceRange={aspect,0,1,0,1};
  a.vkCmdPipelineBarrier(cmd,stagesSrc,stagesDst,0,0,nullptr,0,nullptr,1,&b);
 }
 bool submit(const OwnedQaVkFrame& f){
  if(queueFailure||!validate(f))throw std::runtime_error("owned QA source frame/identity/role/layout rejected");
  const auto status=a.vkGetFenceStatus(ctx.device,f.sourceComplete);
  if(status==VK_NOT_READY)return false;
  vkcheck(status,"source producer fence status");
  auto& s=slots[f.info.slot];const auto old=s.id;
  const auto r=readyFence->GetCompletedValue(),c=retiredFence->GetCompletedValue();
  if(r==UINT64_MAX||c==UINT64_MAX)throw std::runtime_error("QA external device removed");
  if(old&&(r<old||!s.published||c<old))return false; // never deadlock emulation waiting on absent consumer
  vkcheck(a.vkResetCommandBuffer(s.cmd,0),"QA command reset");VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;vkcheck(a.vkBeginCommandBuffer(s.cmd,&bi),"QA command begin");
  for(unsigned j=0;j<5;j++){
   const auto& src=f.images[j];auto& dst=s.image[j];
   const auto aspect=VkImageAspectFlags(j==1?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT);
   // Source completed on this exact queue/family. Preserve the producer's
   // original shader/depth read layout for subsequent owned fixture use.
   imageBarrier(s.cmd,src.image,aspect,src.layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
   imageBarrier(s.cmd,dst.image,VK_IMAGE_ASPECT_COLOR_BIT,old?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,old?VK_QUEUE_FAMILY_EXTERNAL:VK_QUEUE_FAMILY_IGNORED,old?ctx.family:VK_QUEUE_FAMILY_IGNORED);
   if(j==1){
    // Vulkan D32 depth aspect -> device-local transfer buffer -> R32 float
    // color aspect: exact bits, not a prohibited depth/color image copy.
    VkBufferImageCopy b{};b.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};b.imageExtent={320,180,1};
    a.vkCmdCopyImageToBuffer(s.cmd,src.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s.depthBuffer,1,&b);
    VkBufferMemoryBarrier memBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};memBarrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;memBarrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;memBarrier.srcQueueFamilyIndex=memBarrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;memBarrier.buffer=s.depthBuffer;memBarrier.size=VK_WHOLE_SIZE;
    a.vkCmdPipelineBarrier(s.cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&memBarrier,0,nullptr);
    b.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;a.vkCmdCopyBufferToImage(s.cmd,s.depthBuffer,dst.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&b);
   }else{
    VkImageCopy b{};b.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};b.dstSubresource=b.srcSubresource;b.extent={320,180,1};
    a.vkCmdCopyImage(s.cmd,src.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&b);
   }
   imageBarrier(s.cmd,src.image,aspect,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,src.layout,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
   imageBarrier(s.cmd,dst.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,
    VK_ACCESS_TRANSFER_WRITE_BIT,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,ctx.family,VK_QUEUE_FAMILY_EXTERNAL);
  }
  vkcheck(a.vkEndCommandBuffer(s.cmd),"QA command close");
  const uint64_t id=f.info.frameId;
  VkD3D12FenceSubmitInfoKHR fenceInfo{VK_STRUCTURE_TYPE_D3D12_FENCE_SUBMIT_INFO_KHR};fenceInfo.waitSemaphoreValuesCount=old?1:0;fenceInfo.pWaitSemaphoreValues=old?&old:nullptr;fenceInfo.signalSemaphoreValuesCount=1;fenceInfo.pSignalSemaphoreValues=&id;
  VkPipelineStageFlags waitStage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};sub.pNext=&fenceInfo;sub.waitSemaphoreCount=old?1:0;sub.pWaitSemaphores=old?&retiredSem:nullptr;sub.pWaitDstStageMask=old?&waitStage:nullptr;sub.commandBufferCount=1;sub.pCommandBuffers=&s.cmd;sub.signalSemaphoreCount=1;sub.pSignalSemaphores=&readySem;
  auto result=a.vkQueueSubmit(ctx.queue,1,&sub,VK_NULL_HANDLE);if(result!=VK_SUCCESS){queueFailure=true;vkcheck(result,"QA vkQueueSubmit");}
  s.info=f.info;s.id=id;s.published=false;lastSubmitted=id;return true;
 }
 bool completed(ID3D12Fence* fence,uint64_t id)const noexcept{
  if(!fence||!id||id>lastSubmitted)return false;const auto v=fence->GetCompletedValue();return v!=UINT64_MAX&&v>=id;
 }
 std::optional<OwnedQaFrame> poll(uint64_t id){
  if(!id||id>4)return std::nullopt;auto& slot=slots[(id-1)%2];
  if(slot.id!=id||slot.published||!completed(readyFence.Get(),id))return std::nullopt;
  OwnedQaFrame packet{};packet.info=slot.info;
  for(unsigned i=0;i<5;i++)packet.images[i]=share(slot.image[i].dx.Get());
  packet.ready=share(readyFence.Get());packet.retired=share(retiredFence.Get());
  slot.published=true;return std::optional<OwnedQaFrame>(std::move(packet));
 }
 bool waitReady(uint64_t id,uint32_t timeoutMs){
  if(completed(readyFence.Get(),id))return true;
  if(!id||id>lastSubmitted||!readyEvent||!timeoutMs||timeoutMs>5000)return false;
  dxcheck(readyFence->SetEventOnCompletion(id,readyEvent),"QA ready completion event");
  const auto deadline=GetTickCount64()+timeoutMs;
  for(;;){if(completed(readyFence.Get(),id))return true;const auto now=GetTickCount64();
    if(now>=deadline||WaitForSingleObject(readyEvent,DWORD(deadline-now))!=WAIT_OBJECT_0)return false;}
 }
 bool safeClose()const{
  if(queueFailure)return false;
  for(const auto& s:slots)if(s.id&&(!completed(readyFence.Get(),s.id)||(s.published&&!completed(retiredFence.Get(),s.id))))return false;
  return true;
 }
 ~Impl(){
  // Never vkDeviceWaitIdle on a shared Gfxstream device. Owner calls close()
  // after its explicit leases retire and keeps the host device alive.
  if(readyEvent)CloseHandle(readyEvent);
  if(!ctx.device)return;
  for(auto& s:slots){
   for(auto& im:s.image){if(im.image)a.vkDestroyImage(ctx.device,im.image,nullptr);if(im.memory)a.vkFreeMemory(ctx.device,im.memory,nullptr);}
   if(s.depthBuffer)a.vkDestroyBuffer(ctx.device,s.depthBuffer,nullptr);if(s.depthMem)a.vkFreeMemory(ctx.device,s.depthMem,nullptr);
  }
  if(pool)a.vkDestroyCommandPool(ctx.device,pool,nullptr);if(readySem)a.vkDestroySemaphore(ctx.device,readySem,nullptr);if(retiredSem)a.vkDestroySemaphore(ctx.device,retiredSem,nullptr);
 }
};
OwnedQaVkSender::OwnedQaVkSender()=default;
OwnedQaVkSender::~OwnedQaVkSender(){if(!close()){fprintf(stderr,"OWNED_QA_VK sender retained: lease/device not proven retired\n");(void)impl.release();}}
void OwnedQaVkSender::open(const OwnedQaHostVkContext& c){if(impl)throw std::runtime_error("QA sender already open");auto p=std::make_unique<Impl>();p->open(c);impl=std::move(p);}
bool OwnedQaVkSender::submit(const OwnedQaVkFrame& f){if(!impl)throw std::runtime_error("QA sender not open");return impl->submit(f);}
std::optional<OwnedQaFrame> OwnedQaVkSender::poll(uint64_t id){if(!impl)return std::nullopt;return impl->poll(id);}
bool OwnedQaVkSender::ready(uint64_t id)const{return impl&&impl->completed(impl->readyFence.Get(),id);}
bool OwnedQaVkSender::waitReady(uint64_t id,uint32_t timeoutMs){return impl&&impl->waitReady(id,timeoutMs);}
LUID OwnedQaVkSender::adapterLuid()const{return impl?impl->luid:LUID{};}
bool OwnedQaVkSender::retired(uint64_t id)const{return impl&&impl->completed(impl->retiredFence.Get(),id);}
bool OwnedQaVkSender::close()noexcept{if(!impl)return true;if(!impl->safeClose())return false;impl.reset();return true;}
}
