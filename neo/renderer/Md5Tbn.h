#pragma once
// MD5TBN1 bind frames. Call after ALL deformation records have been built,
// before vertex cache upload. The input views and byte buffers must not alias.
// Keep model memory private and writable. A failed check changes no vertices.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace md5tbn {
using Byte = std::uint8_t;
using U32 = std::uint32_t;
struct Surface {
    U32 sourceCount, outputCount, indexCount, mirrorCount;
    const int *mirroredVerts; // mirror i uses mirroredVerts[i] as source
    Byte *verts;              // contiguous 32-byte draw vertices
};
inline U32 Read32(const Byte *p) {
    return U32(p[0]) | U32(p[1])<<8 | U32(p[2])<<16 | U32(p[3])<<24;
}
inline U32 Crc32(const Byte *p, std::size_t length) {
    U32 table[256];
    for (U32 i=0; i<256; ++i) {
        U32 r=i;
        for (int bit=0; bit<8; ++bit) r=(r>>1) ^ ((r & 1u) ? 0xedb88320u : 0u);
        table[i]=r;
    }
    U32 r=0xffffffffu;
    while (length--) r=(r>>8) ^ table[(r ^ *p++) & 255u];
    return ~r;
}
inline bool FrameOK(const Byte *frame) {
    if (frame[3]!=0 || (frame[7]!=0 && frame[7]!=255)) return false;
    int nn=0,tt=0,nt=0;
    for (int i=0; i<3; ++i) {
        int n=2*frame[i]-255, t=2*frame[4+i]-255;
        nn+=n*n; tt+=t*t; nt+=n*t;
    }
    return nn>=64000 && nn<=66050 && tt>=64000 && tt<=66050 && nt>=-1050 && nt<=1050;
}
inline bool Apply(const Byte *data, std::size_t length, U32 meshCrc,
                  const Surface *surfaces, std::size_t count) {
    if (!data || !surfaces || !count || length<24 || std::memcmp(data,"MD5TBN1\0",8)
        || Read32(data+8)!=meshCrc || Read32(data+12)!=count
        || Read32(data+16)!=length-24 || count>(length-24)/12
        || Read32(data+20)!=Crc32(data+24,length-24)) return false;
    std::size_t offset=24;
    for (std::size_t s=0; s<count; ++s) {
        if (length-offset<12) return false;
        const Surface &m=surfaces[s];
        const U32 nv=Read32(data+offset), nt=Read32(data+offset+4), mode=Read32(data+offset+8);
        offset+=12;
        if (!nv || nv>65536 || nv!=m.sourceCount || !nt || m.indexCount%3 || nt!=m.indexCount/3
            || mode>1 || m.mirrorCount>nv || m.outputCount!=nv+m.mirrorCount
            || m.outputCount>65536) return false;
        if (!m.verts || (m.mirrorCount && !m.mirroredVerts)) return false;
        for (U32 j=0; j<m.mirrorCount; ++j)
            if (m.mirroredVerts[j]<0 || U32(m.mirroredVerts[j])>=nv) return false;
        if (mode==0) continue;
        if ((length-offset)/8<nv) return false;
        for (U32 j=0; j<nv; ++j)
            if (!FrameOK(data+offset+8*j)) return false;
        offset+=8*nv;
    }
    if (offset!=length) return false;
    offset=24;
    for (std::size_t s=0; s<count; ++s) {
        const Surface &m=surfaces[s];
        const U32 mode=Read32(data+offset+8);
        offset+=12;
        if (mode==0) continue;
        for (U32 j=0; j<m.outputCount; ++j) {
            const U32 src=(j<m.sourceCount) ? j : U32(m.mirroredVerts[j-m.sourceCount]);
            std::memcpy(m.verts+32*j+16,data+offset+8*src,8);
        }
        offset+=8*m.sourceCount;
    }
    return true;
}
} // namespace md5tbn
