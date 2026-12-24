// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "qa_frame_wire.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <cstring>
#include <cstdlib>
namespace gfxstream::host::vk {
// QA test-only tiny readback of the fixture's five explicitly tagged images.
// No persistent resource ownership escapes the synchronous callback. The
// actual host device and queue execute the GPU copy; nothing crosses to D3D12.
// Caller holds the decoder and queue locks; queue must be private/unshared.
template<class Dispatch> bool qaVerifyNativeFrame(Dispatch* vk,VkDevice dev,VkQueue q,uint32_t family,
 const VkPhysicalDeviceMemoryProperties& mp,const modavd::qa::QaWireFrame& frame){
 using namespace modavd::qa;
 VkBuffer buf=VK_NULL_HANDLE;VkDeviceMemory mem=VK_NULL_HANDLE;VkCommandPool pool=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;
 bool submitted=false;bool completed=false;bool ok=false;
 auto cleanup=[&](){if(submitted&&!completed)return; // device loss handled below, never release in-flight resources
  if(fence)vk->vkDestroyFence(dev,fence,nullptr);if(pool)vk->vkDestroyCommandPool(dev,pool,nullptr);if(buf)vk->vkDestroyBuffer(dev,buf,nullptr);if(mem)vk->vkFreeMemory(dev,mem,nullptr);};
 do {
  VkBufferCreateInfo bi{};bi.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;bi.size=256;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
  if(vk->vkCreateBuffer(dev,&bi,nullptr,&buf)!=VK_SUCCESS)break;
  VkMemoryRequirements req{};vk->vkGetBufferMemoryRequirements(dev,buf,&req);uint32_t mt=0;
  for(;mt<mp.memoryTypeCount;mt++)if((req.memoryTypeBits&(1u<<mt))&&(mp.memoryTypes[mt].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))break;
  if(mt==mp.memoryTypeCount)break;
  VkMemoryAllocateInfo ma{};ma.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;ma.allocationSize=req.size;ma.memoryTypeIndex=mt;
  if(vk->vkAllocateMemory(dev,&ma,nullptr,&mem)!=VK_SUCCESS||vk->vkBindBufferMemory(dev,buf,mem,0)!=VK_SUCCESS)break;
  VkCommandPoolCreateInfo pi{};pi.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;pi.queueFamilyIndex=family;if(vk->vkCreateCommandPool(dev,&pi,nullptr,&pool)!=VK_SUCCESS)break;
  VkCommandBufferAllocateInfo cai{};cai.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;cai.commandPool=pool;cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;cai.commandBufferCount=1;VkCommandBuffer cb=VK_NULL_HANDLE;if(vk->vkAllocateCommandBuffers(dev,&cai,&cb)!=VK_SUCCESS)break;
  VkCommandBufferBeginInfo cbi{};cbi.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;cbi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;if(vk->vkBeginCommandBuffer(cb,&cbi)!=VK_SUCCESS)break;
  for(uint32_t i=0;i<5;i++){
   VkImageMemoryBarrier b{};b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;b.srcAccessMask=i==1?VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT:VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;b.oldLayout=i==1?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=frame.images[i];b.subresourceRange={VkImageAspectFlags(i==1?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT),0,1,0,1};
   vk->vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
   VkBufferImageCopy copy{};copy.bufferOffset=16*i;copy.imageSubresource={b.subresourceRange.aspectMask,0,0,1};copy.imageOffset={frame.tag.knownRectX+20,60,0};copy.imageExtent={1,1,1};vk->vkCmdCopyImageToBuffer(cb,b.image,b.newLayout,buf,1,&copy);
   if(i==1){copy.bufferOffset=96;copy.imageOffset={10,10,0};vk->vkCmdCopyImageToBuffer(cb,b.image,b.newLayout,buf,1,&copy);} // background depth
   if(i==3&&frame.tag.knownDeltaX>0){copy.bufferOffset=112;copy.imageOffset={frame.tag.knownRectX-frame.tag.knownDeltaX,60,0};vk->vkCmdCopyImageToBuffer(cb,b.image,b.newLayout,buf,1,&copy);} // newly uncovered validity
   b.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;b.newLayout=i==1?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;b.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;vk->vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&b);
  }
  VkBufferMemoryBarrier bb{};bb.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;bb.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;bb.dstAccessMask=VK_ACCESS_HOST_READ_BIT;bb.srcQueueFamilyIndex=bb.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;bb.buffer=buf;bb.size=VK_WHOLE_SIZE;vk->vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&bb,0,nullptr);
  if(vk->vkEndCommandBuffer(cb)!=VK_SUCCESS)break;
  VkFenceCreateInfo fc{};fc.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;if(vk->vkCreateFence(dev,&fc,nullptr,&fence)!=VK_SUCCESS)break;
  VkSubmitInfo si{};si.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;si.commandBufferCount=1;si.pCommandBuffers=&cb;
  if(vk->vkQueueSubmit(q,1,&si,fence)!=VK_SUCCESS)break;
  submitted=true;
  // Standalone QA VM, no waits or foreign dependencies are inserted. A stuck
  // GPU is handled by terminating the entire isolated VM, never by freeing a
  // possibly in-flight image. Device loss itself retires private allocations.
  VkResult w=vk->vkWaitForFences(dev,1,&fence,VK_TRUE,UINT64_MAX);completed=w==VK_SUCCESS||w==VK_ERROR_DEVICE_LOST;
  if(!completed){VkResult idle=vk->vkQueueWaitIdle(q);completed=idle==VK_SUCCESS||idle==VK_ERROR_DEVICE_LOST;if(!completed)std::abort();}
  if(w!=VK_SUCCESS)break;
  void* mapped=nullptr;if(vk->vkMapMemory(dev,mem,0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS)break;
  const auto* p=static_cast<const uint8_t*>(mapped);float z=0,zbg=0,mv[2]{};std::memcpy(&z,p+16,4);std::memcpy(mv,p+32,8);std::memcpy(&zbg,p+96,4);bool reset=frame.tag.flags&kReset;
  ok=p[0]>=203&&p[3]==255&&z==.25f&&zbg==1.f&&mv[0]==(reset?0.f:-float(frame.tag.knownDeltaX))&&mv[1]==0.f&&p[48]==(reset?0:255)&&p[64]==0;
  if(frame.tag.knownDeltaX>0)ok=ok&&p[112]==0;
  vk->vkUnmapMemory(dev,mem);
 }while(false);
 cleanup();return ok;
}
}
