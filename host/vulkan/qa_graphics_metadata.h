// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
#include <string>
#include <string_view>
namespace gfxstream::host::vk {
// QA-only scalar metadata. No resource identities, contents, or shader data.
inline bool qaMetadataOptIn(std::string_view token, std::string_view app,
                            std::string_view engine, bool protectedRequested, bool snapshotLoading) {
    // Random per-run tag is a matching capability, NOT a trusted process identity.
    // Restrict runtime use to a clean isolated fixture VM. No name matching of games.
    if (protectedRequested || snapshotLoading || token.size()!=32 || engine!="ModAVD-Metadata-QA-v1") return false;
    for (char c:token) if (!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return false;
    constexpr std::string_view prefix="ModAVD-Metadata-QA-v1:";
    return app.size()==prefix.size()+token.size() && app.substr(0,prefix.size())==prefix && app.substr(prefix.size())==token;
}
inline bool qaMetadataDepth(VkFormat f) {
    switch(f){
        case VK_FORMAT_D16_UNORM: case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D16_UNORM_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return true;
        default: return false;
    }
}
inline bool qaMetadataRG(VkFormat f) {
    switch(f){
        case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8_SINT:
        case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R16G16_SNORM: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16_SFLOAT:
        case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32_SFLOAT: return true;
        default: return false;
    }
}
struct QaGraphicsMetadata {
    bool enabled=false;
    uint32_t images=0, depthImages=0, rgUnclassified=0, transientDepth=0;
    uint32_t renderPasses=0, depthStore=0, depthDontCare=0, depthOther=0, records=0;
    static void inc(uint32_t& n){if(n!=UINT32_MAX)++n;}
    bool recordImage(const VkImageCreateInfo& i){
        // Reject all extended/external imports, even if unprotected, in this MVP.
        if(!enabled || i.pNext || (i.flags&VK_IMAGE_CREATE_PROTECTED_BIT))return false;
        inc(images);
        if(qaMetadataDepth(i.format)&&(i.usage&VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)){
            inc(depthImages);if(i.usage&VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT)inc(transientDepth);
        }
        if(qaMetadataRG(i.format)&&(i.usage&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))inc(rgUnclassified);
        if(records>=64)return false;inc(records);return true;
    }
    template<class Attachment> bool recordDepth(const Attachment& a){
        if(!enabled||!qaMetadataDepth(a.format))return false;
        switch(a.storeOp){case VK_ATTACHMENT_STORE_OP_STORE:inc(depthStore);break;case VK_ATTACHMENT_STORE_OP_DONT_CARE:inc(depthDontCare);break;default:inc(depthOther);break;}
        if(records>=64)return false;inc(records);return true;
    }
};
}
