// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace gfxstream::host::present_input {
constexpr uint32_t kMagic=0x3252504d; // MPR2
constexpr uint16_t kVersion=2;
constexpr size_t kBytes=96;
enum class Op:uint16_t { Hello=0, SfReserve=1, HwcQuery=2, HwcCommit=3, SfCommit=4, Cancel=5 };
enum class Port { SurfaceFlinger, Composer };
struct Packet {
    uint16_t opcode=0;
    uint32_t flags=0;
    uint64_t serial=0, layerFrame=0, graphicBuffer=0, display=0, layer=0;
    uint32_t layerCb=0,targetCb=0,width=0,height=0;
    uint64_t nonceLo=0,nonceHi=0;
};
inline bool readPacket(const uint8_t* data,size_t length,Packet& p) {
    if(!data||length!=kBytes)return false;
    size_t i=0;
    auto le=[&](unsigned n){uint64_t v=0;for(unsigned j=0;j<n;++j)v|=uint64_t(data[i++])<<(j*8);return v;};
    if(le(4)!=kMagic||le(2)!=kVersion)return false;
    Packet t;t.opcode=static_cast<uint16_t>(le(2));
    if(le(4)!=kBytes)return false;
    t.flags=static_cast<uint32_t>(le(4));t.serial=le(8);t.layerFrame=le(8);
    t.graphicBuffer=le(8);t.display=le(8);t.layer=le(8);
    t.layerCb=static_cast<uint32_t>(le(4));t.targetCb=static_cast<uint32_t>(le(4));
    t.width=static_cast<uint32_t>(le(4));t.height=static_cast<uint32_t>(le(4));
    if(le(8)!=0)return false;
    t.nonceLo=le(8);t.nonceHi=le(8);if(i!=kBytes)return false;
    p=t;return true;
}
inline std::array<uint8_t,kBytes> writePacket(const Packet& p) {
    std::array<uint8_t,kBytes> bytes{};size_t i=0;
    auto le=[&](uint64_t v,unsigned n){for(unsigned j=0;j<n;++j)bytes[i++]=uint8_t(v>>(j*8));};
    le(kMagic,4);le(kVersion,2);le(p.opcode,2);le(kBytes,4);le(p.flags,4);
    le(p.serial,8);le(p.layerFrame,8);le(p.graphicBuffer,8);le(p.display,8);le(p.layer,8);
    le(p.layerCb,4);le(p.targetCb,4);le(p.width,4);le(p.height,4);le(0,8);
    le(p.nonceLo,8);le(p.nonceHi,8);
    return bytes;
}
inline bool zeroPayload(const Packet& p) {
    return !p.flags&&!p.serial&&!p.layerFrame&&!p.graphicBuffer&&!p.display&&!p.layer&&
           !p.layerCb&&!p.targetCb&&!p.width&&!p.height;
}
inline bool frameGeometry(const Packet& p) {
    // Restrict V1 to single opaque fullscreen unprotected primary display.
    return p.flags==1 && p.layer && p.width && p.height &&
           p.width<=4096 && p.height<=4096 && uint64_t(p.width)*p.height<=3840ull*2160;
}
inline bool validRequest(Port port,const Packet& p) {
    if(p.nonceLo||p.nonceHi)return false; // only host-authenticated query response carries nonce
    switch(static_cast<Op>(p.opcode)) {
      case Op::Hello:return zeroPayload(p);
      case Op::SfReserve:
      case Op::SfCommit:return port==Port::SurfaceFlinger&&frameGeometry(p)&&p.serial&&p.layerFrame&&
        p.graphicBuffer&&!p.layerCb&&!p.targetCb;
      case Op::HwcQuery:return port==Port::Composer&&frameGeometry(p)&&!p.serial&&!p.layerFrame&&
        !p.graphicBuffer&&p.layerCb&&p.targetCb;
      case Op::HwcCommit:return port==Port::Composer&&frameGeometry(p)&&p.serial&&p.layerFrame&&
        p.graphicBuffer&&p.layerCb&&p.targetCb;
      case Op::Cancel:return p.serial&&p.flags==1;
    }
    return false;
}
inline bool sameLayer(const Packet& a,const Packet& b) {
    return a.display==b.display&&a.layer==b.layer&&a.width==b.width&&a.height==b.height;
}
inline bool sameReserved(const Packet& a,const Packet& b) {
    return sameLayer(a,b)&&a.serial==b.serial&&a.layerFrame==b.layerFrame&&a.graphicBuffer==b.graphicBuffer;
}
} // namespace gfxstream::host::present_input
